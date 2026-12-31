#include "stdafx.h"
#include "Emu/PBD/emulator/match/pbd_lobby_command_steps.h"
#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_host_entropy.h"

namespace pbd::session_runtime
{
	bool lobby_command_steps::run()
	{
		if (accept_continuation() || prepare_selection())
			return false;
		match.lobby.battle_seen = false;
		// The next game's notices: its cover up to its own VS frame, its own first character intro, a drawn game's replay.
		match.lobby.vs_seen = false;
		match.lobby.fight_seen = false;
		match.lobby.game_replay = command.replay;
		if (record_continuation_prefix())
			return false;
		if ((command.rematch && !repick) || match.lobby.preselect)
			pbd::game_overlay::publish(pbd::game_overlay::selection_card(engine.game_overlay.panel));
		return true;
	}

	bool lobby_command_steps::accept_continuation()
	{
		const auto previous = match.lobby.set->rematch_state();
		repick = command.rematch && command.rematch->repick;
		// Only an in-game repick steers the kept fighter and stage.
		tables = repick ? pbd::hidden_selection::read_native_tables() : std::nullopt;
		const auto* recorded = sealed.end_boundary < engine.next_index ? &engine.rows.tick_at(sealed.end_boundary) : nullptr;
		if (recorded && recorded->read && recorded->frame_counter)
			counter = *recorded->frame_counter;
		else if (!pbd::guest_memory::read_word(pbd::supported_game::frame_counter, counter))
		{
			fail("continuation_counter_unreadable");
			return true;
		}
		const char* fault = nullptr;
		if (sealed.terminal != next_set)
			fault = "continuation_set_end_mismatch";
		else if (repick && !tables)
			fault = "repick_tables_unreadable";
		else if (command.rematch && (!previous || !match.lobby.rematch.arm(*command.rematch, *previous,
													  command.replay, engine.generation, engine.next_index, next_set)))
			fault = "rematch_load_refused";
		if (fault)
		{
			fail(fault);
			return true;
		}
#if defined(_WIN32) || defined(__linux__)
		if (next_set && match.peer.link.key_pipe)
		{
			// The launcher may take two seconds to answer. The receive thread keeps its queue meanwhile.
			if (!pbd::peer_key_pipe::install(match.peer.link.auth, *match.peer.link.key_pipe, match.peer.role, match.peer.session, command.next_set_id))
			{
				match.lobby.set->refuse("peer_auth_key_unavailable", "The next set's private authentication is unavailable.");
				end_at_guard("peer_auth_key_unavailable", guard_record::detail);
				return true;
			}
			match.peer.link.auth_set_id = command.next_set_id;
			// The receive thread queues only what the new key opens from here on, so what it already did stays.
			std::lock_guard lock(match.peer.rx.mutex);
			std::erase_if(match.peer.rx.queue, [&auth = match.peer.link.auth](const auto& packet)
				{
					return !auth.current(packet.auth_epoch);
				});
		}
#endif
		// The stock Ranked screens in the game this command starts, planned before the driver writes its start.
		const auto rank_screens = profiles().plan_rank_screens(command, next_set);
		const u32 segment = recorded && recorded->read ? recorded->session_segment : engine.session.segments.number;
		if (!(next_set ? match.lobby.set->next_set(command, sealed.end_boundary, counter, segment) :
						 match.lobby.set->continue_game(command, sealed.end_boundary, counter, segment)))
		{
			end_at_guard("lobby_next_game_refused", guard_record::detail);
			return true;
		}
		if (next_set)
		{
			// The stakes and placement counts belonged to the finished set; the launcher sends the new set's after this
			// acknowledgement.
			match.lobby.rank_stakes.reset();
			match.lobby.agreed_stakes.reset();
			match.lobby.placements = {};
			match.peer.delay.samples.next_set();
			match.peer.link.terminal_epoch.store(~u64{0}, std::memory_order_release);
			pbd_session_log.notice("Lobby set: the next set %s (first to %u) starts at game 1 from boundary %u.", manifest.set_id,
				manifest.first_to_games, sealed.end_boundary);
		}
		profiles().arm_rank_screens(rank_screens);

		return false;
	}

	bool lobby_command_steps::prepare_selection()
	{
		if (repick)
		{
			if (prepare_repick())
				return true;
		}
		else if (command.rematch)
		{
			match.lobby.selection.reset();
			match.lobby.select_timer.reset();
			// The command can arrive after the mode_init barrier, while this first update is held for the lobby.
			// Arm its exit gate before resuming; waiting for another scene change would miss the whole loader.
			if (engine.session.enabled && match.peer.enabled && engine.session.gate.enabled &&
				engine.session.segments.scene == pbd::supported_game::scene::mode_init && engine.session.gate.seg != engine.session.segments.number)
			{
				engine.session.gate.arm(engine.session.segments.number, false);
				pbd::fn_hook::gate_ready_tick.store(0);
				pbd::fn_hook::gate_hold.store(1);
				pbd::fn_hook::rematch_vs_init_gate.store(true, std::memory_order_release);
			}
		}
		// Any other game goes through the character select and starts its countdowns. After a plain Rematch, which has none,
		// the timer is made anew.
		else if (!pbd::select_timer::arm_select(match.lobby.select_timer, manifest.selection.character_seconds, manifest.selection.stage_seconds,
					 match.peer.role, command.random_stage, command.random_stage ? host_random_word() : 0))
		{
			match.lobby.set->refuse("selection_timer_unavailable", "The in-game selection countdowns could not be armed.");
			end_at_guard("selection_timer_unavailable", guard_record::detail);
			return true;
		}
		else if (command.random_stage)
			pbd_session_log.notice("Lobby set: game %u has a random stage: its stage countdown starts at zero.", command.game_number);

		return false;
	}

	bool lobby_command_steps::prepare_repick()
	{
		// Change character: the stock select runs again, steered for the kept fighter and stage, with the loser
		// picking. Every word is frozen and recorded, so all games run the same select.
		const auto& load = *command.rematch;
		const u32 chooser = *load.repick;
		match.lobby.selection = std::make_unique<pbd::hidden_selection::driver>();
		if (!match.lobby.selection->begin({load.selected.rows[0], load.selected.rows[1], load.selected.stage, manifest.rounds_per_game,
											  match.peer.role, chooser, pbd::hidden_selection::selection_samples + manifest.selection.character_seconds * 60},
				std::move(*tables), engine.next_index))
		{
			match.lobby.set->refuse(match.lobby.selection->error(), "The kept fighter or the stage is unavailable in this game.");
			end_at_guard("lobby_repick_refused", guard_record::detail);
			return true;
		}
		if (engine.session.mask_start && match.lobby.selection->owns_input() && (match.lobby.selection->confirm_button() & pad_bits::start))
		{
			match.lobby.set->refuse("selection_costume_masked", "This costume needs a selection button disabled by the session settings.");
			end_at_guard("selection_costume_masked", guard_record::detail);
			return true;
		}
		match.lobby.select_timer.emplace();
		if (!match.lobby.select_timer->begin_repick(manifest.selection.character_seconds, match.peer.role, chooser))
		{
			match.lobby.set->refuse("selection_timer_unavailable", "The in-game selection countdowns could not be armed.");
			end_at_guard("selection_timer_unavailable", guard_record::detail);
			return true;
		}
		pbd_session_log.notice("Lobby set: game %u: the %s side changes character; the other fighter and the stage stay.",
			command.game_number, chooser ? "Right" : "Left");
		return false;
	}

	bool lobby_command_steps::record_continuation_prefix()
	{
		// The exclusive end callback may already have executed while its confirmed result was published.
		// Its real neutral input belongs to the next game's presentation, so preserve that row instead of inventing one.
		for (u32 boundary = sealed.end_boundary; boundary < engine.next_index; ++boundary)
		{
			const auto& tick = engine.rows.tick_at(boundary);
			if (!engine.rows.sample_at(boundary).completed || !tick.read)
			{
				fail("continuation_sample_missing");
				return true;
			}
			pbd::match_recording::observation observed{};
			observed.boundary = boundary;
			const auto classified = pbd::match_recording::classify(tick.scene[0], 0, false);
			observed.native_phase = classified.value;
			observed.phase_verified = classified.verified;
			if (!match.lobby.set->record(observed, {}))
			{
				end_at_guard("continuation_record_refused", guard_record::detail);
				return true;
			}
		}

		return false;
	}
} // namespace pbd::session_runtime
