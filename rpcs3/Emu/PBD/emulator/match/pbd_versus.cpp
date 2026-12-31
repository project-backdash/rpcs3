#include "stdafx.h"
#include "Emu/PBD/emulator/match/pbd_versus.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_stage_names.h"

#include <mutex>

namespace pbd::versus
{
	namespace
	{
		std::mutex published_mutex;
		view published;
		std::uint64_t published_revision = 0;

		// Both players chose a visible character and costume. Loading skips handicap and stage navigation.
		bool locked(const pbd::hidden_selection::observation& now)
		{
			return now.verified && now.committed_row <= supported_game::max_character_row &&
			       (now.state == handicap || now.state == stage || now.state == stage_done);
		}
	} // namespace

	void director::release_all()
	{
		m_release.fill(true);
	}

	void director::start(next choice, u32 random)
	{
		release_all();
		if (choice == next::new_players)
		{
			m_known = false;
			m_previous = {};
			return;
		}
		if (choice == next::select_character || choice == next::exit_to_launcher)
			return;
		if (!m_known)
		{
			load_failed();
			return;
		}
		m_plan = plan{choice, m_previous, choice == next::select_stage};
		if (choice == next::rematch_random_stage)
			m_plan->selected.stage = draw_stage(random, m_previous.stage);
		m_load_from = m_tick;
	}

	void director::choose_stage(u16 pressed)
	{
		if (pressed & circle)
		{
			m_plan.reset();
			m_menu = {true, static_cast<u32>(next::select_stage), m_last, m_menu.player};
			return;
		}
		const auto& names = pbd::stage_names::names;
		const auto found = std::find_if(names.begin(), names.end(), [&](const auto& entry)
			{
				return entry.first == m_plan->selected.stage;
			});
		const auto row = static_cast<u32>(found == names.end() ? 0 : found - names.begin());
		if (pressed & (left | up))
			m_plan->selected.stage = names[(row + names.size() - 1) % names.size()].first;
		else if (pressed & (right | down))
			m_plan->selected.stage = names[(row + 1) % names.size()].first;
		if (pressed & cross)
		{
			m_plan->choose_stage = false;
			m_load_from = m_tick;
		}
	}

	void director::load_failed()
	{
		m_plan.reset();
		release_all();
		// The rows can still be locked, so the next load waits for each player to choose again.
		m_rechoose.fill(true);
		m_notice = "The game could not be started. Choose your characters.";
		m_notice_until = m_tick + notice_frames;
	}

	bool director::load_refused(bool partly_set)
	{
		if (!partly_set)
			load_failed();
		return !partly_set;
	}

	void director::run_plan(bool at_select, u16 pressed, output& out)
	{
		out.words = {u16{0}, u16{0}};
		if (m_plan->choose_stage)
			choose_stage(pressed);
		else if (m_tick - m_load_from > load_limit)
			load_failed();
		else if (at_select && !m_plan->submitted)
		{
			out.direct_start = m_plan->selected;
			m_plan->submitted = true;
		}
	}

	void director::run_menu(const frame& f, output& out)
	{
		out.words = {u16{0}, u16{0}};
		if (m_tick < m_menu_from)
		{
			m_menu.held = f.words;
			return;
		}
		if (const auto choice = versus::step(m_menu, f.words))
		{
			out.leave = *choice == next::exit_to_launcher;
			out.new_players = *choice == next::new_players;
			start(*choice, f.random);
		}
	}

	void director::run_setups(const frame& f, const std::array<u16, sides>& pressed, output& out)
	{
		for (unsigned i = 0; i < sides; ++i)
		{
			const auto& now = f.players[i];
			auto& panel = m_setup[i];
			// A new occupant may already be holding a button. Drop the previous device's editor and wait for release.
			if (panel.open && m_setup_device[i] != f.devices[i])
			{
				panel = {};
				m_release[i] = f.words[i] != 0;
				out.words[i] = u16{0};
				continue;
			}
			if (panel.open)
			{
				const auto before = panel.current;
				const auto effect = versus::step(panel, f.words[i]);
				if (effect == setup_effect::changed)
				{
					if (f.submit_layout && !f.submit_layout({f.devices[i], panel.current}))
						panel.current = before;
					else
						out.changed[i] = panel.current;
				}
				if (effect == setup_effect::closed)
					m_release[i] = true;
				out.words[i] = u16{0};
				continue;
			}
			if (!m_release[i] && (pressed[i] & triangle) && !f.devices[i].empty() && now.verified && now.state != stage)
			{
				m_setup_device[i] = f.devices[i];
				const auto& buttons = f.read_layout ? f.read_layout(f.devices[i], i) : f.layouts[i];
				open_setup(panel, f.names[i], buttons, f.words[i]);
				out.words[i] = u16{0};
				continue;
			}
			if (m_release[i] || (now.verified && now.state != choosing))
			{
				out.words[i] = u16{0};
				continue;
			}
			out.hidden[i] = triangle | r1 | versus::select | ((f.words[i] & versus::select) ? versus::start : u16{0});
			if (now.verified && now.state == choosing && (f.words[i] & r1))
				out.added[i] = triangle;
		}
	}

	output director::step(const frame& f)
	{
		++m_tick;
		output out;
		for (unsigned i = 0; i < sides; ++i)
			m_leave_hold[i] = f.versus && (f.words[i] & leave_chord) == leave_chord ? m_leave_hold[i] + 1 : 0;
		// Once, for the player who has held it longest.
		out.leave = std::max(m_leave_hold[0], m_leave_hold[1]) == leave_frames;
		std::array<u16, sides> pressed{};
		for (unsigned i = 0; i < sides; ++i)
		{
			pressed[i] = static_cast<u16>(f.words[i] & ~m_last[i]);
			m_last[i] = f.words[i];
			if (!f.words[i])
				m_release[i] = false;
		}
		if (!f.versus)
		{
			m_setup = {};
			m_menu = {};
			m_plan.reset();
			m_played = m_known = false;
			m_loser.reset();
			m_rechoose = {};
			for (unsigned i = 0; i < sides; ++i)
				if (m_release[i])
					out.words[i] = u16{0};
			return out;
		}
		if (f.scene == supported_game::scene::round_play)
		{
			m_played = true;
			m_loser.reset();
			const auto& left = f.players[0];
			if (left.applied_verified)
			{
				m_previous = {{left.applied_left, left.applied_right}, left.applied_stage};
				m_known = pbd::rematch::valid(m_previous);
			}
		}
		const bool selecting = f.scene == supported_game::scene::character_select;
		// The native streaks are cleared on the first verified select, even when the screen is still settling.
		if (selecting && m_played && !m_loser && f.wins_verified)
			m_loser = f.wins[0] ? 1u : 0u;
		const bool at_select = selecting && f.subscene == supported_game::scene::nothing_pending && (!m_played || m_loser);
		if (supported_game::battle_scene(f.scene))
			m_rechoose = {};
		if (!at_select)
		{
			for (unsigned i = 0; i < sides; ++i)
				if (m_setup[i].open)
					m_release[i] = true;
			m_setup = {};
			if (m_plan && supported_game::battle_scene(f.scene))
			{
				m_plan.reset();
				release_all();
			}
		}
		if (m_plan)
		{
			run_plan(at_select, pressed[m_menu.player], out);
			return out;
		}
		if (!at_select)
		{
			// START is kept from the game during the round call and the fight; in other phases it keeps its skip action.
			if (f.scene == supported_game::scene::round_play)
				out.hidden.fill(
					f.phase == supported_game::battle_phase::round_call || f.phase == supported_game::battle_phase::fight ? leave_chord : versus::select);
			for (unsigned i = 0; i < sides; ++i)
				if (m_release[i])
					out.words[i] = u16{0};
			return out;
		}
		if (m_played)
		{
			m_played = false;
			m_menu = {true, 0, f.words, *m_loser};
			m_loser.reset();
			m_menu_from = m_tick + menu_settle;
			m_setup = {};
		}
		if (m_menu.open)
		{
			run_menu(f, out);
			return out;
		}
		for (unsigned i = 0; i < sides; ++i)
			if ((f.players[i].verified && f.players[i].state == choosing) || (!m_release[i] && !m_setup[i].open && (pressed[i] & cross)))
				m_rechoose[i] = false;
		if (!m_rechoose[0] && !m_rechoose[1] && !m_setup[0].open && !m_setup[1].open && locked(f.players[0]) && locked(f.players[1]))
		{
			m_plan = plan{next::rematch_random_stage, {{f.players[0].committed_row, f.players[1].committed_row}, draw_stage(f.random)}, false, true};
			m_load_from = m_tick;
			out.words = {u16{0}, u16{0}};
			out.direct_start = m_plan->selected;
			return out;
		}
		run_setups(f, pressed, out);
		// A locked pad is otherwise held back. Circle reaches the game so that a player can give up the fighter.
		for (unsigned i = 0; i < sides; ++i)
			if (m_rechoose[i] && !m_release[i] && !m_setup[i].open && locked(f.players[i]))
				out.words[i] = static_cast<u16>(f.words[i] & circle);
		return out;
	}

	view director::snapshot(const frame& f) const
	{
		view out;
		const bool at_select = f.versus && f.scene == supported_game::scene::character_select && f.subscene == supported_game::scene::nothing_pending;
		out.menu = m_menu.open && at_select;
		out.menu_focus = m_menu.focus;
		out.menu_player = m_menu.player;
		out.select = at_select && !out.menu && !m_plan;
		for (unsigned i = 0; i < sides; ++i)
		{
			out.empty[i] = f.devices[i].empty();
			const auto& panel = m_setup[i];
			if (!panel.open)
				continue;
			auto& shown = out.setup[i];
			shown.open = true;
			shown.checking = panel.checking;
			shown.refused = panel.refused;
			shown.focus = panel.focus;
			shown.name = panel.name;
			for (u32 row = 0; row < action_rows; ++row)
			{
				const auto tokens = pbd::controllers::settings::slot_tokens(panel.current, action_of(row), false);
				shown.buttons[row] = tokens.empty() ? std::string(pbd::controllers::settings::no_button) : tokens;
			}
			if (panel.checking)
			{
				shown.live = f.words[i];
				shown.attacks = attacks_of(panel.current, f.words[i]);
			}
		}
		if (m_plan && at_select)
		{
			out.banner = m_plan->choose_stage ? "Select Stage: " + std::string(pbd::stage_names::name(m_plan->selected.stage)) +
			                                        "  Left/Right: Choose | Cross: Start | Circle: Back" :
			                                    std::string(next_labels[static_cast<u32>(m_plan->choice)]);
		}
		if (m_tick < m_notice_until && at_select)
			out.banner = m_notice;
		for (unsigned i = 0; i < sides; ++i)
			if (at_select && !out.menu && !m_plan && m_rechoose[i] && locked(f.players[i]))
				out.banner = "The game could not be started. Press Cross to try again.";
		if (const unsigned longest = m_leave_hold[1] > m_leave_hold[0] ? 1 : 0; m_leave_hold[longest] >= leave_shown)
		{
			out.banner = "Leaving Versus";
			out.leave_player = longest;
		}
		return out;
	}

	void publish(const view& value)
	{
		std::lock_guard lock(published_mutex);
		if (value == published)
			return;
		published = value;
		++published_revision;
	}

	std::pair<view, std::uint64_t> read()
	{
		std::lock_guard lock(published_mutex);
		return {published, published_revision};
	}
} // namespace pbd::versus
