#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/match/pbd_spectator_boundary_steps.h"
#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/match/pbd_vs_cards.h"
#include "Emu/RSX/Utils/rsx_utils.h"

namespace pbd::session_runtime
{
	bool spectator_boundary_steps::run(const match_pass& view)
	{
		if (prepare_channel())
			return true;
		if (engine.direct_match.live_inputs())
		{
			// The recorded game is already in its fight when its inputs begin, so its Ranked screens take the
			// values its start recorded before the stock initializer runs.
			if (!engine.direct_match.begun())
			{
				if (pbd::rank_screens::enabled())
					pbd::rank_screens::arm(engine.direct_match.rank_screens().value_or(pbd::rank_stakes::game_values{}), engine.direct_match.player_ranks());
				return false;
			}
			const auto anchor = engine.direct_match.start_boundary();
			if (anchor == ~0u || !channel.set_native_anchor(anchor))
			{
				terminal("capsule_native_anchor_unavailable");
				return true;
			}
			if (engine.next_index == anchor)
			{
				engine.session.segments.number = channel.identity().session_segment();
				pbd::fn_hook::current_segment.store(engine.session.segments.number);
			}
		}
		if (wait_input())
			return true;
		return apply_frame(view);
	}

	void spectator_boundary_steps::terminal(const char* reason)
	{
		if (!channel.stopped())
			channel.refuse(reason);
		if (channel.stopped())
			finish(user_stopped);
		else
			end_at_guard(reason, guard_record::detail);
	}

	bool spectator_boundary_steps::prepare_channel()
	{
		if (!channel.prepared())
		{
			// The clean start, then what the start sync made of the set's seed at this boundary.
			u32 counter = 0;
			const auto identity = Emu.PBDGetCheckpointBootIdentity();
			if (!start_clean() || channel.identity().recipe != pbd::configuration::current().find("PBD_MATCH_REPLAY_RECIPE_SHA256") ||
				!pbd::guest_memory::read_word(pbd::supported_game::frame_counter, counter) ||
				(!engine.direct_match.live_inputs() && (!engine.session.generator_syncs || !engine.session.random_panel_syncs)) ||
				!channel.prepare(engine.generation, ppu.id, engine.next_index, counter, identity->sha256, channel.identity().emulator))
			{
				terminal("clean_start_unverified");
				return true;
			}
		}
		if (channel.identity().direct_start && !engine.direct_match.live_inputs() &&
			!engine.next_index && !match.lobby.rematch.active())
		{
			pbd::rematch::options rules;
			const auto& picks = channel.identity();
			if (!pbd::rematch::capture_options(ppu, rules, true) || rules.rounds != picks.rounds ||
				!match.lobby.rematch.arm_start({{picks.left, picks.right}, picks.stage}, rules, engine.generation, engine.next_index))
			{
				terminal("spectator_direct_start_unverified");
				return true;
			}
		}

		return false;
	}

	bool spectator_boundary_steps::stop_requested()
	{
		// The boundary's own look for STOP comes only after a frame, and none may be coming.
		if (!engine.stop_file.written())
			return false;
		finish(user_stopped);
		return true;
	}

	void spectator_boundary_steps::read_pad()
	{
		// The watcher reads the same physical buttons as Settings, before the game controller's filter.
		const bool claimed = pbd::settings_menu::claimed();
		const u16 closing = pbd::settings_menu::closing_buttons();
		channel.read_pad(static_cast<u16>(pbd_spectator_pad_word() & ~closing), claimed, (pbd_spectator_dpad_word() & ~closing & pbd::pad_bits::up) != 0);
	}

	void spectator_boundary_steps::wait_poll(u32 polls)
	{
		if (polls % 20 == 0)
			rsx::set_native_ui_flip();
		sleep_unlocked(ppu, std::chrono::milliseconds(5));
	}

	bool spectator_boundary_steps::wait_round()
	{
		wait_from = session_clock::now();
		u32 polls = 0;
		const auto service = [&](bool idle)
		{
			if (stop_requested() || check_input_deadline())
				return false;
			read_pad();
			if (idle)
				wait_poll(polls++);
			return true;
		};
		if (channel.await_round(service, session_clock::now))
			return false;
		if (engine.reason.load() == collecting)
			terminal("spectator_control_refused");
		return true;
	}

	bool spectator_boundary_steps::wait_input()
	{
		// Nothing for 130 s ends the watch, unless the launcher's waiting control says the source is between games or in its next
		// game's select; a real stall still ends with its own reason.
		wait_from = session_clock::now();
		wait_game = channel.games_begun();
		for (u32 polls = 0; !spectator.frame; ++polls)
		{
			if (stop_requested())
				return true;
			const auto read_options = [this](pbd::rematch::options& rules)
			{
				return pbd::rematch::capture_options(ppu, rules);
			};
			if (!channel.poll_control(read_options) || !channel.healthy())
			{
				terminal("spectator_control_refused");
				return true;
			}
			if (const char* left_out = channel.take_left_out())
				pbd_session_log.warning("Spectator: a %s cannot be shown and is left out; the watch goes on.", left_out);
			if (const auto load = channel.take_rematch();
				load && !match.lobby.rematch.arm(load->first, load->second, load->first.next_game == load->second.game, engine.generation, engine.next_index))
			{
				terminal("spectator_rematch_unverified");
				return true;
			}
			// A new game gets its own input deadline, independent of the time spent between games.
			if (channel.games_begun() != wait_game)
			{
				wait_game = channel.games_begun();
				wait_from = session_clock::now();
			}
			read_pad();
			if (observe_game_end())
				return true;
			if (!channel.poll_input([](const std::uint8_t* bytes, std::size_t size)
					{
						pbd::spectator::digest out{};
						mbedtls_sha256_ret(bytes, size, out.data(), 0);
						return out;
					}))
			{
				terminal("spectator_input_refused");
				return true;
			}
			spectator.frame = channel.reserve();
			if (spectator.frame)
				break;
			if (check_input_deadline())
				return true;
			wait_poll(polls);
		}

		return false;
	}

	static std::optional<pbd::spectator::local_channel::final_score> read_final_score()
	{
		u32 left = 0, right = 0;
		std::array<be_t<s16>, 2> left_result{}, right_result{};
		std::array<u8, 3> winner{};
		if (!read_word(game_address::actor_pointers[0], left) || !read_word(game_address::actor_pointers[1], right) ||
			left != game_address::actor(0) || right != game_address::actor(1) ||
			!pbd::guest_memory::access(left + actor_field::result, left_result.data(), sizeof(left_result), false) ||
			!pbd::guest_memory::access(right + actor_field::result, right_result.data(), sizeof(right_result), false) ||
			!pbd::guest_memory::access(pbd::game_profile::winner_bytes, winner.data(), winner.size(), false))
			return {};
		return pbd::spectator::local_channel::final_score{{left_result[0], right_result[0]}, pbd::rank_stakes::winner_side(winner)};
	}

	bool spectator_boundary_steps::observe_game_end()
	{
		if (!channel.awaiting_end())
			return false;
		// Only a verified intro can put the channel in play. A final score is meaningful only after
		// the game has left that battle, never while the scene is unknown.
		using exit_state = pbd::spectator::local_channel::exit_state;
		u32 scene = 0;
		auto state = exit_state::unread;
		if (read_word(pbd::supported_game::scene_address, scene))
			state = pbd::supported_game::battle_scene(scene) ? exit_state::in_battle : exit_state::left_battle;
		const auto score = state == exit_state::left_battle ? read_final_score() : std::nullopt;
		if (!channel.finish_game(engine.next_index, state, score))
		{
			terminal("natural_end_unverified");
			return true;
		}
		if (state == exit_state::unread)
			pbd_session_log.warning("Spectator: game %u exhausted the source at boundary %u; local exit unread.", channel.game(), engine.next_index);
		else if (!score)
			pbd_session_log.warning("Spectator: the score of game %u could not be read at boundary %u; the watch goes on.", channel.game(), engine.next_index);
		else if (channel.drawn())
			pbd_session_log.notice("Spectator: game %u was drawn at boundary %u.", channel.game(), engine.next_index);
		return false;
	}

	bool spectator_boundary_steps::check_input_deadline()
	{
		if (pbd_emulation_stopping(ppu))
		{
			// This stop ends the watch as the session's teardown would; only the atomic first reason is read.
			const auto [first, reason] = ending();
			if ((first == collecting || first == emulation_stopped) && pbd::session_mode::window_closed_by_player())
				channel.close("window_closed");
			terminal(reason);
			return true;
		}
		if (const auto outcome = pbd::spectator::input_wait_outcome(wait_from, channel.alive_at(), session_clock::now());
			outcome != pbd::spectator::wait_outcome::waiting)
		{
			// A drawn game whose replay never began ends the watch as a stop with the draw's notice, not a fault.
			if (channel.drawn())
				channel.close("draw_replay");
			const char* reason = pbd::spectator::wait_reason(outcome);
			pbd_session_log.warning("Spectator: no input for game %u at boundary %u (%s).",
				channel.between_games() ? channel.next_game() : channel.game(), engine.next_index, reason);
			terminal(reason);
			return true;
		}

		return false;
	}

	bool spectator_boundary_steps::follows(u32 next) const
	{
		return next >= engine.next_index && next - engine.next_index <= max_updates / 2 && next < engine.rows.extent();
	}

	bool spectator_boundary_steps::apply_frame(const match_pass& view)
	{
		const auto& frame = *spectator.frame;
		const u32 native_boundary = channel.watch_native_boundary(frame.boundary);
		u32 scene = 0;
		if (!follows(native_boundary) || !read_word(pbd::supported_game::scene_address, scene) || frame.scene != scene)
		{
			// Where this game stood when it parted from the players' games; read only at the refusal.
			u32 phase = ~0u, current = ~0u, counter = ~0u;
			read_word(game_address::pending_phase, phase);
			read_word(game_address::current_phase, current);
			read_word(game_address::battle_counter, counter);
			pbd_session_log.error("Spectator coordinate refusal: game %u frame %u, recorded boundary %u/scene %u, native next %u/scene %u, "
								  "phase %u, current %u, battle counter %u",
				channel.game(), channel.consumed(), frame.boundary, frame.scene, engine.next_index, scene, phase, current, counter);
			terminal("native_scene_or_boundary_mismatch");
			return true;
		}
		const auto following_scene = channel.following_scene();
		if (frame.scene == pbd::supported_game::scene::mode_init && following_scene && *following_scene != pbd::supported_game::scene::mode_init &&
			*following_scene != pbd::supported_game::scene::resource_load)
		{
			terminal("natural_vs_init_transition_invalid");
			return true;
		}
		pbd::fn_hook::spectator_vs_init_gate.store(frame.scene == pbd::supported_game::scene::mode_init ?
													   (following_scene && *following_scene == pbd::supported_game::scene::resource_load ? 2u : 1u) :
													   0u,
			std::memory_order_release);
		// Peer alignment holes are explicit native coordinates, never neutral filler rows.
		engine.align_boundary(native_boundary);
		playback.replay.sync[frame.segment] = frame.counter;
		match.lobby.look_slots = frame.look_slots;
		if (scene == pbd::supported_game::scene::resource_load && !profiles().write_custom_looks(engine.next_index, scene))
		{
			terminal("custom_catalogue_rejected");
			return true;
		}
		pbd::fn_hook::gate_hold.store(frame.gate_hold, std::memory_order_release);
		// Read the watched game's pending phase for the watcher's own screen.
		channel.observe_phase(scene, view.pending_phase());
		// The watched players' names and ranks drawn from the game's records. Display only.
		std::array<u32, 2> rows{~0u, ~0u};
		read_word(game_address::selected_rows[0], rows[0]);
		read_word(game_address::selected_rows[1], rows[1]);
		const auto ranks = channel.player_ranks(rows);
		profiles().store_game_profiles({channel.display().left_name, channel.display().right_name}, profiles().with_kept_promotions(ranks));
		profiles().store_game_records({});
		// The stock Ranked screens write what the players' games wrote in this game; a promotion the
		// game showed stays in the records until the next game's setup.
		if (pbd::rank_screens::enabled() && pbd::rank_stakes::values_may_change(scene))
			pbd::rank_screens::arm(channel.rank_screens().value_or(pbd::rank_stakes::game_values{}), ranks);
		publish_vs_cards(scene);
		// Confirmed character-select frames need the same catch-up pacing as combat; loading keeps its I/O cadence.
		// A catch-up on screen draws one frame per live frame period and one under the cover draws none; either way it is silent.
		const bool fast = channel.display().catch_up && (scene == pbd::supported_game::scene::character_select || pbd::supported_game::battle_scene(scene));
		pace(fast, channel.display().hidden || !channel.visible());
		pbd::player_volume::apply(fast || channel.display().hidden || !channel.visible());

		return false;
	}

	void spectator_boundary_steps::publish_vs_cards(u32 scene)
	{
		// The watcher's VS cards while the watched game passes its VS screen. Display only.
		if (const auto& watch_screen = channel.screen(); watch_screen && watch_screen->first_to)
		{
			const bool vs = pbd::vs_cards::vs_scene(scene);
			if (vs || match.lobby.vs_cards_shown)
			{
				match.lobby.vs_cards_shown = vs;
				if (!vs)
					return pbd::vs_cards::hide(engine.generation);
				pbd::vs_cards::set_view set;
				set.names = {channel.display().left_name, channel.display().right_name};
				if (channel.has_rank_profiles())
				{
					std::array<u32, 2> rows{~0u, ~0u};
					read_word(game_address::selected_rows[0], rows[0]);
					read_word(game_address::selected_rows[1], rows[1]);
					const auto ranks = profiles().with_kept_promotions(channel.player_ranks(rows));
					for (u32 side = 0; side < 2; ++side)
						set.plates[side] = {pbd::game_overlay::plate::kind::rank, ranks[side], 0, 0};
				}
				set.local = 0;
				set.game_number = channel.game();
				set.first_to = watch_screen->first_to;
				// Over a cover the cards keep the names; over the stock VS screen its portraits show them.
				set.over_cover = pbd::vs_cards::watch_over_cover(pbd::spectator::watch_capable(), channel.visible());
				pbd::vs_cards::publish_view(engine.generation, set, scene);
			}
		}
		else if (match.lobby.vs_cards_shown)
		{
			match.lobby.vs_cards_shown = false;
			pbd::vs_cards::hide(engine.generation);
		}
	}
} // namespace pbd::session_runtime
