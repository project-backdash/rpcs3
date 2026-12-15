#pragma once

#include "pbd_versus_model.h"

namespace pbd::versus
{
	class director
	{
		struct plan
		{
			next choice = next::rematch;
			pbd::rematch::selection selected;
			bool choose_stage = false, submitted = false;
		};
		std::array<setup, sides> m_setup{};
		menu m_menu{};
		std::optional<plan> m_plan;
		bool m_played = false;
		pbd::rematch::selection m_previous;
		bool m_known = false;
		u32 m_tick = 0, m_load_from = 0;
		std::array<bool, sides> m_release{};
		std::array<u16, sides> m_last{};
		std::string m_notice;
		u32 m_notice_until = 0, m_menu_from = 0, m_leave_hold = 0;

		void release_all()
		{
			m_release.fill(true);
		}
		void start(next choice, u32 random)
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
		void choose_stage(u16 pressed)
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

	public:
		void load_failed()
		{
			m_plan.reset();
			release_all();
			m_notice = "The game could not be started. Choose your characters.";
			m_notice_until = m_tick + notice_frames;
		}

		output step(const frame& f)
		{
			++m_tick;
			output out;
			const bool holding = f.versus && std::any_of(f.words.begin(), f.words.end(), [](u16 w)
												 {
													 return (w & leave_chord) == leave_chord;
												 });
			m_leave_hold = holding ? m_leave_hold + 1 : 0;
			out.leave = m_leave_hold == leave_frames;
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
				for (unsigned i = 0; i < sides; ++i)
					if (m_release[i])
						out.words[i] = u16{0};
				return out;
			}
			if (f.scene == game_scene)
			{
				m_played = true;
				const auto& left = f.players[0];
				if (left.applied_verified)
				{
					m_previous = {{left.applied_left, left.applied_right}, left.applied_stage};
					m_known = pbd::rematch::valid(m_previous);
				}
			}
			const bool at_select = f.scene == select_scene && f.subscene == select_subscene;
			if (!at_select)
			{
				for (unsigned i = 0; i < sides; ++i)
					if (m_setup[i].open)
						m_release[i] = true;
				m_setup = {};
				if (m_plan && (f.scene == load_scene || f.scene == game_scene))
				{
					m_plan.reset();
					release_all();
				}
			}
			if (m_plan)
			{
				out.words = {u16{0}, u16{0}};
				if (m_plan->choose_stage)
					choose_stage(pressed[m_menu.player]);
				else if (m_tick - m_load_from > load_limit)
					load_failed();
				else if (at_select && !m_plan->submitted)
				{
					out.direct_start = m_plan->selected;
					m_plan->submitted = true;
				}
				return out;
			}
			if (!at_select)
			{
				if (f.scene == game_scene)
					out.hidden.fill(f.phase == round_intro_phase || f.phase == fight_phase ? leave_chord : versus::select);
				for (unsigned i = 0; i < sides; ++i)
					if (m_release[i])
						out.words[i] = u16{0};
				return out;
			}
			if (m_played)
			{
				m_played = false;
				m_menu = {true, 0, f.words, f.wins[0] ? 1u : 0u};
				m_menu_from = m_tick + menu_settle;
				m_setup = {};
			}
			if (m_menu.open)
			{
				out.words = {u16{0}, u16{0}};
				if (m_tick < m_menu_from)
				{
					m_menu.held = f.words;
					return out;
				}
				if (const auto choice = versus::step(m_menu, f.words))
				{
					out.leave = *choice == next::exit_to_launcher;
					out.new_players = *choice == next::new_players;
					start(*choice, f.random);
				}
				return out;
			}
			// Both players chose a visible character and costume. Loading skips handicap and stage navigation.
			const auto locked = [](const auto& now)
			{
				return now.verified && now.committed_row <= 84 && (now.state == handicap || now.state == stage || now.state == 14);
			};
			if (!m_setup[0].open && !m_setup[1].open && locked(f.players[0]) && locked(f.players[1]))
			{
				m_plan = plan{next::rematch_random_stage, {{f.players[0].committed_row, f.players[1].committed_row}, draw_stage(f.random)}, false, true};
				m_load_from = m_tick;
				out.words = {u16{0}, u16{0}};
				out.direct_start = m_plan->selected;
				return out;
			}
			for (unsigned i = 0; i < sides; ++i)
			{
				const auto& now = f.players[i];
				auto& panel = m_setup[i];
				if (panel.open)
				{
					const auto effect = versus::step(panel, f.words[i]);
					if (effect == setup_effect::changed)
						out.changed[i] = panel.current;
					if (effect == setup_effect::closed)
						m_release[i] = true;
					out.words[i] = u16{0};
					continue;
				}
				if ((pressed[i] & triangle) && !f.devices[i].empty() && now.verified && now.state != stage)
				{
					open_setup(panel, f.names[i], f.layouts[i], f.words[i]);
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
			return out;
		}

		view snapshot(const frame& f) const
		{
			view out;
			const bool at_select = f.versus && f.scene == select_scene && f.subscene == select_subscene;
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
					const auto tokens = pbd::settings_menu::slot_tokens(panel.current, action_of(row), false);
					shown.buttons[row] = tokens.empty() ? std::string(pbd::settings_menu::no_button) : tokens;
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
			if (m_leave_hold >= leave_shown)
			{
				out.banner = "Leaving Versus";
				for (unsigned i = 0; i < sides; ++i)
					if ((f.words[i] & leave_chord) == leave_chord)
						out.leave_player = i;
			}
			return out;
		}
	};

	// The director's view for the overlay to draw, with a revision that changes with it.
	namespace detail
	{
		inline std::mutex mutex;
		inline view shown;
		inline std::uint64_t revision = 0;
	} // namespace detail

	inline void publish(const view& value)
	{
		std::lock_guard lock(detail::mutex);
		if (value == detail::shown)
			return;
		detail::shown = value;
		++detail::revision;
	}

	inline std::pair<view, std::uint64_t> read()
	{
		std::lock_guard lock(detail::mutex);
		return {detail::shown, detail::revision};
	}
} // namespace pbd::versus
