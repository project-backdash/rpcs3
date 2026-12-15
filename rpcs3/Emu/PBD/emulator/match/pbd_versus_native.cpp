#include "stdafx.h"
#include "pbd_versus_native.h"
#include "pbd_versus_costumes.h"
#include "Emu/PBD/core/match/pbd_player_seats.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_versus_input.h"
#include "Emu/PBD/emulator/customs/pbd_custom_editor.h"
#include "Emu/PBD/emulator/customs/pbd_custom_catalogue_native.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"

#include <chrono>
#include <mutex>
#include <random>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

LOG_CHANNEL(pbd_versus_log, "PBD Versus");

namespace pbd::versus
{
	namespace
	{
		// Throttle director steps across repeated port reads; intervening reads reuse the last output.
		constexpr auto frame_gap = std::chrono::milliseconds(10);
		// VS win halfwords: each player's streak, then the extra counter advanced by the right player's wins.
		constexpr std::array<u32, 3> streak_words{pbd::replay_memory::left_wins, pbd::replay_memory::right_wins, game_address::streak_extra};
		// The save's stage-list flags: the table-of-contents slot that points at the save object, the object's field holding
		// their address, and the flag that puts the original stages in the stage list.
		constexpr u32 stage_list_owner = 0x46ee04, stage_list_field = 0x230;
		constexpr u8 original_stages_flag = 0x10;

		struct runtime
		{
			std::mutex mutex;
			director steps;
			output last;
			std::optional<pbd::rematch::selection> pending;
			std::chrono::steady_clock::time_point stepped{};
			std::mt19937 random{std::random_device{}()};
			u64 generation = 0;
			bool supported = false;
			// The VS mode was on at the last step, so its next opening frees the players (pbd_versus_input.h opened).
			bool versus = false;
			// A player held START + SELECT at the last step.
			bool chord = false;
			// The screen last logged: game mode, scene, subscene and each player's select state.
			std::array<u32, 5> logged{};
			std::array<pbd::costume_select::row, sides> costumes;
			std::array<std::optional<pbd::costume_select::card>, sides> looks;
			pbd::custom_files::practice costume_files;
			bool at_select = false, looks_pending = false;
			bool menu_logged = false;
			std::array<u16, sides> menu_words{};
		};

		runtime& state()
		{
			static runtime value;
			return value;
		}

		// The players' controllers: id, name and layout as the backend plays them now.
		void controllers(frame& f)
		{
			const auto seated = pbd::controllers::seats::read();
			const auto settings = pbd::controllers::settings::read();
			for (unsigned i = 0; i < sides; ++i)
			{
				f.devices[i] = seated.ids[i];
				f.names[i] = seated.names[i];
				f.layouts[i] = default_layout();
				for (const auto& d : settings.devices)
					if (d.id == seated.ids[i] && d.mapped)
						f.layouts[i] = d.mapping;
				f.words[i] = input::words()[i].load(std::memory_order_acquire);
			}
		}

		void step(runtime& s)
		{
			frame f;
			const auto mode = guest_code::read_optional_word(pbd::supported_game::game_mode_address),
					   scene = guest_code::read_optional_word(pbd::supported_game::scene_address),
					   subscene = guest_code::read_optional_word(pbd::supported_game::subscene_address);
			if (!mode || !scene || !subscene)
				return;
			f.versus = *mode == 4;
			input::active().store(f.versus, std::memory_order_release);
			f.phase = guest_code::read_optional_word(game_address::pending_phase).value_or(0);
			if (f.versus && !s.versus)
				input::opened().fetch_add(1, std::memory_order_acq_rel);
			s.versus = f.versus;
			f.scene = *scene;
			f.subscene = *subscene;
			for (unsigned i = 0; i < sides; ++i)
			{
				be_t<u16> wins{};
				if (vm::try_access(streak_words[i], &wins, sizeof(wins), false))
					f.wins[i] = wins;
			}
			// Both players get the full stage list: set the flag before stage select builds its lists.
			if (f.versus && f.scene == select_scene)
				if (const auto owner = guest_code::read_optional_word(stage_list_owner); owner && *owner)
					if (const auto bits = guest_code::read_optional_word(*owner + stage_list_field); bits && *bits)
					{
						u8 flags = 0;
						if (vm::try_access(*bits, &flags, sizeof(flags), false) && !(flags & original_stages_flag))
						{
							flags |= original_stages_flag;
							vm::try_access(*bits, &flags, sizeof(flags), true);
						}
					}
			// Clear streaks after sampling the winner, before they can appear in the next game.
			if (f.versus && f.scene == select_scene)
				for (const u32 address : streak_words)
				{
					be_t<u16> wins{};
					if (vm::try_access(address, &wins, sizeof(wins), false) && wins)
					{
						wins = 0;
						vm::try_access(address, &wins, sizeof(wins), true);
					}
				}
			for (u32 i = 0; i < sides; ++i)
				if (const auto seen = pbd::hidden_selection::read_native_observation(i))
					f.players[i] = *seen;
			controllers(f);
			f.random = static_cast<u32>(s.random());
			s.last = s.steps.step(f);
			if (pbd::custom_wire::enabled() && pbd::custom_catalogue::current())
			{
				const auto shown = s.steps.snapshot(f);
				if (shown.select && !s.at_select)
					s.costume_files = pbd::custom_files::read_practice(pbd::configuration::current().path("PBD_MENU_CHANNEL") / "practice-looks.json");
				s.at_select = shown.select;
				pbd::costume_panel::snapshot view{s.generation};
				if (const auto tables = pbd::hidden_selection::read_native_tables(); tables && shown.select)
					for (u32 side = 0; side < sides; ++side)
					{
						const auto customs = pbd::custom_wire::choices(s.costume_files.table, f.players[side].base_character);
						const auto choice = step_costume(s.costumes[side], *tables, f, shown, s.last, side, customs);
						if (!choice)
							continue;
						if (choice->picked)
							s.looks[side] = choice->picked;
						if (s.costumes[side].open() || (!view.visible && !s.costumes[side].choices().empty()))
							view = pbd::costume_panel::compose(s.generation, side, s.costumes[side]);
					}
				for (auto& card : view.cards)
					for (const auto& label : s.costume_files.labels)
						if (label.row == card.look.row && label.slot == (card.slot ? *card.slot + 1 : 0))
						{
							card.display_name = label.name;
							card.picture = label.picture;
						}
				if (!shown.select)
					s.costumes = {};
				pbd::costume_panel::publish(std::move(view));
			}
			if (s.last.new_players)
				input::opened().fetch_add(1, std::memory_order_acq_rel);
			if (s.last.direct_start)
				s.pending = s.last.direct_start;
			if (!f.versus)
				s.pending.reset();
			// One line when a player's START + SELECT goes down and one when its hold leaves, so a log shows how far a leave got.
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
			const auto shown = s.steps.snapshot(f);
			if (shown.menu && !s.menu_logged)
				pbd_versus_log.notice("After-game result: wins %u/%u; player %u chooses",
					f.wins[0], f.wins[1], shown.menu_player + 1);
			if (shown.menu && (!s.menu_logged || f.words != s.menu_words))
				pbd_versus_log.notice("After-game input: words %04x/%04x controllers \"%s\"/\"%s\" focus %u",
					f.words[0], f.words[1], f.devices[0], f.devices[1], shown.menu_focus);
			s.menu_logged = shown.menu;
			s.menu_words = f.words;
			// One line each time the screen changes, so a log shows the path the director followed.
			const std::array<u32, 5> screen{*mode, f.scene, f.subscene, f.players[0].verified ? f.players[0].state : ~0u,
				f.players[1].verified ? f.players[1].state : ~0u};
			if (screen != s.logged)
			{
				s.logged = screen;
				pbd_versus_log.notice("mode %u scene %u subscene %u states %d %d: select %d menu %d banner \"%s\"", screen[0], screen[1],
					screen[2], static_cast<s32>(screen[3]), static_cast<s32>(screen[4]), shown.select, shown.menu, shown.banner);
			}
			publish(shown);
			for (unsigned i = 0; i < sides; ++i)
			{
				input::panel()[i].store(shown.setup[i].open, std::memory_order_release);
				if (s.last.changed[i])
					pbd::controllers::settings::submit({f.devices[i], *s.last.changed[i]});
			}
			// At the select the buttons pick and confirm as themselves; in a game they are the actions the layouts give them.
			input::select().store(f.versus && f.scene == select_scene, std::memory_order_release);
		}
	} // namespace

	port_word at_read(u32 port) noexcept
	{
		if (pbd::session_mode::customize() || pbd::custom_editor::blocks_saves(static_cast<u64>(Emu.GetEmulationIdentifier())))
		{
			if (pbd::custom_editor::trial_pad.load(std::memory_order_acquire))
				return {port == 0 ? pbd::custom_editor::trial_word.load(std::memory_order_acquire) : u16{0}};
			return port == 0 ? port_word{} : port_word{u16{0}};
		}
		try
		{
			if (port >= sides)
				return {};
			auto& s = state();
			std::lock_guard lock(s.mutex);
			const u64 generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			if (generation != s.generation)
			{
				// Each boot reads the game afresh: its executable, and the select's tables when a rematch needs them.
				s.generation = generation;
				s.supported = Emu.GetTitleID() == pbd::supported_game::title_id && Emu.GetExecutableHash() == pbd::supported_game::executable_hash;
				pbd_versus_log.notice("offline Versus %s for %s %s", s.supported ? "on" : "off", Emu.GetTitleID(), Emu.GetExecutableHash());
				s.steps = {};
				s.last = {};
				s.pending.reset();
				s.versus = false;
				s.costumes = {};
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
			bool dress = false;
			const auto generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			{
				std::lock_guard lock(s.mutex);
				if (!s.supported || s.generation != generation)
					return true;
				request = std::exchange(s.pending, {});
				looks = s.looks;
				if (s.looks_pending && guest_code::read_optional_word(pbd::supported_game::scene_address) == 2u)
				{
					dress = true;
					s.looks_pending = false;
				}
			}
			if (dress && pbd::custom_catalogue::current())
			{
				// The outgoing selector fills the cards before resource scene 2. Apply the saved look after that fill.
				bool dressed = true;
				for (u32 side = 0; side < sides; ++side)
				{
					const u32 row = guest_code::read_optional_word(game_address::selected_rows[0] + side * 4).value_or(~0u);
					const auto* base = pbd::custom_look::catalogue_row(row);
					if (!base)
					{
						dressed = false;
						break;
					}
					std::array<u8, pbd::custom_look::blocks_size> saved{}, held{};
					const auto look = looks[side] && looks[side]->look.row == row ? looks[side]->look : pbd::custom_look::look{row};
					dressed = vm::try_access(pbd::custom_look::save_blocks_address(base->fighter), saved.data(), saved.size(), false) && dressed;
					auto blocks = pbd::custom_look::record_blocks(saved, look);
					dressed = vm::try_access(pbd::custom_look::record_address(side), blocks.data(), blocks.size(), true) && dressed;
					dressed = vm::try_access(pbd::custom_look::record_address(side), held.data(), held.size(), false) && held == blocks && dressed;
				}
				pbd_versus_log.notice("Local costumes at resource scene: records written %u", dressed);
			}
			if (!request)
				return true;
			const pbd::replay_native::choices selected{request->rows[0], request->rows[1], request->stage};
			const char* refusal = "versus_direct_start_refused";
			bool applied = false;
			// Scheduler work raised after the owner is serviced waits until the setters return (see owner_guard).
			if (pbd::replay_native::service_owner(owner, generation, &refusal))
			{
				const pbd::replay_native::owner_guard admission(owner);
				applied = pbd::replay_native::can_prepare_resources(owner, generation, selected, &refusal) &&
				          pbd::replay_native::apply_handicap_options(owner, generation, 100, 100) &&
				          pbd::replay_native::prepare_resources(owner, generation, selected, &refusal);
			}
			if (!applied)
			{
				pbd_versus_log.error("Offline Versus direct start refused: %s", refusal);
				return false;
			}
			{
				std::lock_guard lock(s.mutex);
				s.looks_pending = pbd::custom_wire::enabled() && pbd::custom_catalogue::current();
			}
			pbd_versus_log.notice("Offline Versus direct load: rows %u/%u stage %u", selected.left, selected.right, selected.stage);
			return true;
		}
		catch (...)
		{
			pbd_versus_log.error("Offline Versus direct start failed.");
			return false;
		}
	}
} // namespace pbd::versus
