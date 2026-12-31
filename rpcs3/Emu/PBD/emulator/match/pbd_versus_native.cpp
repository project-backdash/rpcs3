#include "stdafx.h"
#include "pbd_versus_native.h"
#include "pbd_versus_costumes.h"
#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/match/pbd_player_seats.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_versus_input.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/customs/pbd_custom_editor.h"
#include "Emu/PBD/emulator/customs/pbd_custom_catalogue_native.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/replay/pbd_replay_native.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/emulator/session/pbd_host_entropy.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <random>
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"

LOG_CHANNEL(pbd_versus_log, "PBD Versus");

namespace pbd::versus
{
	namespace
	{
		// Throttle director steps across repeated port reads; intervening reads reuse the last output.
		constexpr auto frame_gap = std::chrono::milliseconds(10);
		// VS result halfwords: each player's wins, then the drawn games.
		constexpr std::array<u32, 3> streak_words{pbd::replay_memory::left_wins, pbd::replay_memory::right_wins, pbd::replay_memory::drawn_games};

		struct runtime
		{
			std::mutex mutex;
			director steps;
			output last;
			std::optional<pbd::rematch::selection> pending;
			std::chrono::steady_clock::time_point stepped{};
			std::mt19937 random{pbd::session_runtime::host_random_word()};
			u64 generation = 0;
			bool supported = false;
			// The VS mode was on at the last step, so its next opening frees the players (pbd_versus_input.h opened).
			bool versus = false;
			// A player held START + SELECT at the last step.
			bool chord = false;
			// The screen last logged: game mode, scene, subscene and each player's select state.
			std::array<u32, 5> logged{};
			std::array<pbd::costume_select::row, sides> costumes;
			// The game's character tables, read once as a select opens and kept until it closes: they do not change in it.
			std::optional<pbd::hidden_selection::tables> tables;
			std::array<std::optional<pbd::costume_select::card>, sides> looks;
			pbd::custom_files::practice costume_files;
			bool at_select = false, looks_pending = false;
			bool menu_logged = false;
			std::array<std::string, sides> previous_devices{};
			std::array<u16, sides> menu_words{};
		};

		runtime& state()
		{
			static runtime value;
			return value;
		}

		// The players' controllers: id, name and layout as the backend plays them now.
		void controllers(const runtime& s, frame& f)
		{
			const auto seated = pbd::controllers::seats::read();
			f.read_layout = pbd::controllers::settings::seated_layout;
			f.submit_layout = pbd::controllers::settings::submit;
			for (unsigned i = 0; i < sides; ++i)
			{
				f.devices[i] = seated.ids[i];
				f.names[i] = seated.names[i];
				f.words[i] = input::words()[i].read(s.menu_logged && s.previous_devices[i] == f.devices[i]);
			}
		}

		// Both players get the full stage list: set the flag before stage select builds its lists.
		void offer_every_stage()
		{
			const auto owner = guest_memory::read<u32>(pbd::stage_rule::save_object_slot);
			if (!owner || !*owner)
				return;
			const auto bits = guest_memory::read<u32>(*owner + pbd::stage_rule::stage_list_field);
			u8 flags = 0;
			if (!bits || !*bits || !pbd::guest_memory::access(*bits, &flags, sizeof(flags), false) || (flags & pbd::stage_rule::original_stages))
				return;
			flags |= pbd::stage_rule::original_stages;
			pbd::guest_memory::access(*bits, &flags, sizeof(flags), true);
		}

		void read_wins(frame& f)
		{
			for (unsigned i = 0; i < sides; ++i)
			{
				be_t<u16> wins{};
				if (!pbd::guest_memory::access(streak_words[i], &wins, sizeof(wins), false))
					f.wins_verified = false;
				else
					f.wins[i] = wins;
			}
		}

		void clear_wins()
		{
			for (const u32 address : streak_words)
			{
				be_t<u16> wins{};
				if (pbd::guest_memory::access(address, &wins, sizeof(wins), false) && wins)
				{
					wins = 0;
					pbd::guest_memory::access(address, &wins, sizeof(wins), true);
				}
			}
		}

		// The costume rows of the select: reads what they need as it opens, steps both, and shows the one in use.
		void step_costumes(runtime& s, const frame& f, const view& shown)
		{
			if (shown.select && !s.at_select)
				s.costume_files = pbd::custom_files::read_practice(pbd::configuration::current().path("PBD_MENU_CHANNEL") / "practice-looks.json");
			s.at_select = shown.select;
			if (!shown.select)
				s.tables.reset();
			else if (!s.tables)
				s.tables = pbd::hidden_selection::read_native_tables();
			pbd::costume_panel::snapshot view{s.generation};
			if (s.tables)
				for (u32 side = 0; side < sides; ++side)
				{
					auto& row = s.costumes[side];
					const auto choice = step_costume(row, *s.tables, f, shown, s.last, side, s.costume_files.table);
					if (!choice)
						continue;
					if (choice->picked)
						s.looks[side] = choice->picked;
					if (row.open() || (!view.visible && !row.choices().empty()))
						view = pbd::costume_panel::compose(s.generation, side, row);
				}
			pbd::costume_panel::add_labels(view, s.costume_files.labels);
			if (!shown.select)
				s.costumes = {};
			pbd::costume_panel::publish(std::move(view));
		}

		// One line when a player's START + SELECT goes down and one when its hold leaves, so a log shows how far a leave got.
		void step_leave(runtime& s, const frame& f)
		{
			bool chord = false;
			for (unsigned i = 0; i < sides; ++i)
				if ((f.words[i] & leave_chord) == leave_chord)
				{
					chord = true;
					if (!s.chord)
						pbd_versus_log.notice("START + SELECT down on player %u (scene %u phase %u)", i + 1, f.scene, f.phase);
				}
			s.chord = chord;
			if (s.last.leave)
			{
				const bool asked = pbd::settings_menu::request_leave(pbd::settings_menu::entry::launcher);
				pbd_versus_log.notice("START + SELECT held: %s", asked ? "back to the launcher" : "no launcher to return to (no request file)");
			}
		}

		// Lines for the menu after a game and for each change of screen, so a log shows the path the director followed.
		void log_screen(runtime& s, const frame& f, u32 mode, const view& shown)
		{
			if (shown.menu && !s.menu_logged)
				pbd_versus_log.notice("After-game result: wins %u/%u; player %u chooses",
					f.wins[0], f.wins[1], shown.menu_player + 1);
			if (shown.menu && (!s.menu_logged || f.words != s.menu_words))
				pbd_versus_log.notice("After-game input: words %04x/%04x controllers \"%s\"/\"%s\" focus %u",
					f.words[0], f.words[1], f.devices[0], f.devices[1], shown.menu_focus);
			s.menu_logged = shown.menu;
			s.menu_words = f.words;
			const std::array<u32, 5> screen{mode, f.scene, f.subscene, f.players[0].verified ? f.players[0].state : ~0u,
				f.players[1].verified ? f.players[1].state : ~0u};
			if (screen == s.logged)
				return;
			s.logged = screen;
			pbd_versus_log.notice("mode %u scene %u subscene %u states %d %d: select %d menu %d banner \"%s\"", screen[0], screen[1],
				screen[2], static_cast<s32>(screen[3]), static_cast<s32>(screen[4]), shown.select, shown.menu, shown.banner);
		}

		void step(runtime& s)
		{
			const auto mode = guest_memory::read<u32>(pbd::supported_game::game_mode_address),
					   scene = guest_memory::read<u32>(pbd::supported_game::scene_address),
					   subscene = guest_memory::read<u32>(pbd::supported_game::subscene_address);
			if (!mode || !scene || !subscene)
				return;
			frame f;
			f.versus = *mode == pbd::supported_game::versus_mode;
			f.scene = *scene;
			f.subscene = *subscene;
			f.phase = guest_memory::read<u32>(game_address::pending_phase).value_or(0);
			read_wins(f);
			const bool at_select = f.versus && f.scene == pbd::supported_game::scene::character_select;
			input::active().store(f.versus, std::memory_order_release);
			if (f.versus && !s.versus)
				input::opened().fetch_add(1, std::memory_order_acq_rel);
			s.versus = f.versus;
			if (at_select)
			{
				offer_every_stage();
				// The winner is sampled by now; left standing, the streak would appear in the next game.
				if (f.wins_verified)
					clear_wins();
			}
			for (u32 i = 0; i < sides; ++i)
				if (const auto seen = pbd::hidden_selection::read_native_observation(i))
					f.players[i] = *seen;
			controllers(s, f);
			f.random = static_cast<u32>(s.random());
			s.last = s.steps.step(f);
			const auto shown = s.steps.snapshot(f);
			if (pbd::custom_wire::enabled() && pbd::custom_catalogue::current())
				step_costumes(s, f, shown);
			if (s.last.new_players)
				input::opened().fetch_add(1, std::memory_order_acq_rel);
			if (s.last.direct_start)
				s.pending = s.last.direct_start;
			if (!f.versus)
				s.pending.reset();
			step_leave(s, f);
			log_screen(s, f, *mode, shown);
			s.previous_devices = std::move(f.devices);
			publish(shown);
			for (unsigned i = 0; i < sides; ++i)
				input::panel()[i].store(shown.setup[i].open, std::memory_order_release);
			// At the select the buttons pick and confirm as themselves; in a game they are the actions the layouts give them.
			input::select().store(at_select, std::memory_order_release);
		}

		// Dresses both fighters in the looks picked at the select, or in their costumes' defaults. The outgoing selector fills
		// the records before the resource load, so this comes after that fill.
		void dress(const std::array<std::optional<pbd::costume_select::card>, sides>& looks)
		{
			bool dressed = true;
			for (u32 side = 0; side < sides; ++side)
			{
				const u32 row = guest_memory::read<u32>(game_address::selected_rows[side]).value_or(~0u);
				const bool picked = looks[side] && looks[side]->look.row == row;
				dressed = pbd::custom_look::write_record(pbd::guest_memory::access, side, picked ? looks[side]->look : pbd::custom_look::look{row}) && dressed;
			}
			pbd_versus_log.notice("Local costumes at resource scene: records written %u", dressed);
		}

		// Has the game load a rematch's fighters and stage, past the select.
		bool load(ppu_thread& owner, u64 generation, const pbd::rematch::selection& wanted, bool& partly_set)
		{
			const pbd::replay_native::choices selected{wanted.rows[0], wanted.rows[1], wanted.stage};
			const char* refusal = "versus_direct_start_refused";
			bool applied = false;
			// Scheduler work raised after the owner is serviced waits until the setters return (see owner_guard).
			if (pbd::replay_native::service_owner(owner, generation, &refusal))
			{
				const pbd::replay_native::owner_guard guard(owner);
				if (pbd::replay_native::can_prepare_resources(owner, generation, selected, &refusal))
				{
					applied = pbd::replay_native::apply_handicap_options(owner, generation, 100, 100, &partly_set) &&
					          pbd::replay_native::prepare_resources(owner, generation, selected, &refusal);
				}
			}
			if (applied)
				pbd_versus_log.notice("Offline Versus direct load: rows %u/%u stage %u", selected.left, selected.right, selected.stage);
			else
				pbd_versus_log.error("Offline Versus direct start refused: %s", refusal);
			return applied;
		}
	} // namespace

	port_word at_read(u32 port) noexcept
	{
		if (pbd::session_mode::customize() || pbd::custom_editor::blocks_saves(static_cast<u64>(Emu.GetEmulationIdentifier())))
			return port == 0 ? port_word{} : port_word{u16{0}};
		try
		{
			if (port >= sides)
				return {};
			auto& s = state();
			std::lock_guard lock(s.mutex);
			const u64 generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			if (generation != s.generation)
			{
				// Each boot checks its own executable and keeps nothing of the game before it.
				s.generation = generation;
				s.supported = pbd::supported_executable::running();
				pbd_versus_log.notice("offline Versus %s for %s %s", s.supported ? "on" : "off", Emu.GetTitleID(), Emu.GetExecutableHash());
				s.steps = {};
				s.menu_logged = false;
				s.last = {};
				s.pending.reset();
				s.versus = false;
				s.costumes = {};
				s.tables.reset();
				s.looks = {};
				s.at_select = s.looks_pending = false;
			}
			if (!s.supported)
				return {};
			const auto now = std::chrono::steady_clock::now();
			if (now - s.stepped >= frame_gap)
			{
				s.stepped = now;
				step(s);
			}
			return {s.last.words[port], s.last.hidden[port], s.last.added[port]};
		}
		catch (...)
		{
			// The pad keeps its own word. Pads are read every frame, so only the first failure is logged.
			static std::atomic<bool> logged{false};
			if (!logged.exchange(true))
				pbd_versus_log.error("Offline Versus pad read failed: %s", pbd::current_exception_text());
			return {};
		}
	}

	bool frame_boundary(ppu_thread& owner, u32 address) noexcept
	{
		if (!pbd::session_mode::offline_versus() || address != pbd::supported_game::boundary_pc ||
			owner.id != pbd::supported_game::main_ppu_id || pbd::practice::native::in_native_call())
			return true;
		try
		{
			auto& s = state();
			std::optional<pbd::rematch::selection> request;
			std::array<std::optional<pbd::costume_select::card>, sides> looks;
			bool load_started = false;
			const auto generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			{
				std::lock_guard lock(s.mutex);
				if (!s.supported || s.generation != generation)
					return true;
				request = std::exchange(s.pending, {});
				if (s.looks_pending && guest_memory::read<u32>(pbd::supported_game::scene_address) == pbd::supported_game::scene::resource_load)
				{
					load_started = true;
					looks = s.looks;
					s.looks_pending = false;
				}
			}
			if (load_started && pbd::custom_catalogue::current())
				dress(looks);
			if (!request)
				return true;
			if (bool partly_set = false; !load(owner, generation, *request, partly_set))
			{
				std::lock_guard lock(s.mutex);
				return s.steps.load_refused(partly_set);
			}
			std::lock_guard lock(s.mutex);
			s.looks_pending = pbd::custom_wire::enabled() && pbd::custom_catalogue::current();
			return true;
		}
		catch (...)
		{
			pbd_versus_log.error("Offline Versus direct start failed.");
			return false;
		}
	}
} // namespace pbd::versus
