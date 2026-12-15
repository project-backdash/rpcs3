#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"

// One command of the launcher's lobby set channel: the next game of the set, a rematch or the next set.
namespace pbd::session_runtime
{
	struct lobby_command_steps : boundary
	{
		const pbd::set_channel::command& command;
		const bool next_set;
		const pbd::set_channel::manifest& manifest;
		bool repick = false;
		u32 counter = 0;
		std::optional<pbd::lobby_set::sealed_game_result> sealed;
		std::optional<pbd::hidden_selection::tables> tables;
		lobby_command_steps(boundary call, const pbd::set_channel::command& request, bool restart_set)
			: boundary(call), command(request), next_set(restart_set), manifest(match.lobby.channel->identity()) {}
		void run()
		{
			if (accept_continuation())
				return;
			if (prepare_selection())
				return;
			match.lobby.battle_seen = false;
			// The next game's notices: its cover up to its own VS frame, its own first character intro, a drawn game's replay.
			match.lobby.vs_seen = false;
			match.lobby.fight_seen = false;
			match.lobby.game_replay = command.replay;
			if (record_continuation_prefix())
				return;
			publish_through(engine.next_index);
			if ((command.rematch && !repick) || match.lobby.preselect)
				pbd::game_overlay::publish(pbd::game_overlay::selection_card(engine.game_overlay.panel));
			return;
		}

		bool accept_continuation()
		{
			sealed = match.lobby.set->sealed_game();
			const auto previous = match.lobby.set->rematch_state();
			repick = command.rematch && command.rematch->repick;
			// Only an in-game repick steers the kept fighter and stage.
			tables = repick ? pbd::hidden_selection::read_native_tables() : std::nullopt;
			if (sealed && sealed->end_boundary < engine.next_index && engine.tick_at(sealed->end_boundary).read)
				counter = engine.tick_at(sealed->end_boundary).frame_counter;
			else if (!read_word(pbd::supported_game::frame_counter, counter))
			{
				finish(guard_failed);
				return true;
			}
			if (!sealed || sealed->terminal != next_set || (repick && !tables) ||
				(command.rematch && (!previous || !match.lobby.rematch.arm(*command.rematch, *previous,
													  command.replay, engine.generation, engine.next_index, next_set))))
			{
				finish(guard_failed);
				return true;
			}
#if defined(_WIN32) || defined(__linux__)
			if (next_set && match.peer.link.key_pipe)
			{
				std::lock_guard lock(match.peer.rx.mutex);
				if (!pbd::peer_key_pipe::install(match.peer.link.auth, *match.peer.link.key_pipe, match.peer.role, match.peer.session, command.next_set_id))
				{
					match.lobby.set->refuse("peer_auth_key_unavailable", "The next set's private authentication is unavailable.");
					finish(guard_failed);
					return true;
				}
				match.peer.link.auth_set_id = command.next_set_id;
				match.peer.rx.queue.clear();
			}
#endif
		// The stock Ranked screens in the game this command starts, planned before the driver writes its start.
			const auto rank_screens = profile_steps{engine, match, spectator}.plan_rank_screens(command, next_set);
			if (!(next_set ? match.lobby.set->next_set(command, sealed->end_boundary, counter) :
							 match.lobby.set->continue_game(command, sealed->end_boundary, counter)))
			{
				finish(guard_failed);
				return true;
			}
		if (next_set)
		{
			// The stakes and placement counts belonged to the finished set; the launcher sends the new set's after this
			// acknowledgement.
			match.lobby.rank_stakes.reset();
			match.lobby.agreed_stakes.reset();
			match.lobby.placements = {};
			match.peer.link.terminal_idle.store(false, std::memory_order_release);
			pbd_session_log.notice("Lobby set: the next set %s (first to %u) starts at game 1 from boundary %u.", manifest.set_id,
				manifest.first_to_games, sealed->end_boundary);
		}
		profile_steps{engine, match, spectator}.arm_rank_screens(rank_screens);

		return false;
	}

	bool prepare_selection()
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
			// The command can arrive after the scene-1 barrier, while this first update is held for the lobby.
			// Arm its exit gate before resuming; waiting for another scene change would miss the whole loader.
			if (engine.session.enabled && match.peer.enabled && engine.session.gate.enabled && engine.session.segments.scene == 1u &&
				engine.session.gate.seg != engine.session.segments.number)
			{
				engine.session.gate.seg = engine.session.segments.number;
				engine.session.gate.ready = 0;
				engine.session.gate.opened = false;
				engine.session.gate.waiting = false;
				pbd::fn_hook::gate_ready_tick.store(0);
				pbd::fn_hook::gate_hold.store(1);
				pbd::fn_hook::rematch_vs_init_gate.store(true, std::memory_order_release);
			}
		}
		// Older commands retain their original selection contract; a resolved load never enters its countdowns. The stock
		// select after a plain Rematch (which dropped the timer) arms a fresh one.
		else if (!pbd::select_timer::arm_select(match.lobby.select_timer, manifest.selection.character_seconds, manifest.selection.stage_seconds,
					 match.peer.role, command.random_stage, command.random_stage ? host_random_word() : 0))
		{
			match.lobby.set->refuse("selection_timer_unavailable", "The in-game selection countdowns could not be armed.");
			finish(guard_failed);
			return true;
		}
		else if (command.random_stage)
			pbd_session_log.notice("Lobby set: game %u has a random stage: its stage countdown starts at zero.", command.game_number);

		return false;
	}

	bool prepare_repick()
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
			finish(guard_failed);
			return true;
		}
		if (engine.session.mask_start && match.lobby.selection->owns_input() && (match.lobby.selection->confirm_button() & session_start_bit))
		{
			match.lobby.set->refuse("selection_costume_masked", "This costume needs a selection button disabled by the session settings.");
			finish(guard_failed);
			return true;
		}
		match.lobby.select_timer.emplace();
		if (!match.lobby.select_timer->begin_repick(manifest.selection.character_seconds, match.peer.role, chooser))
		{
			match.lobby.set->refuse("selection_timer_unavailable", "The in-game selection countdowns could not be armed.");
			finish(guard_failed);
			return true;
		}
		pbd_session_log.notice("Lobby set: game %u: the %s side changes character; the other fighter and the stage stay.",
			command.game_number, chooser ? "Right" : "Left");
		return false;
	}

	bool record_continuation_prefix()
	{
		// The exclusive end callback may already have executed while its confirmed result was published.
		// Its real neutral input belongs to the next game's presentation, so preserve that row instead of inventing one.
		for (u32 boundary = sealed->end_boundary; boundary < engine.next_index; ++boundary)
		{
			const auto& tick = engine.tick_at(boundary);
			if (!engine.sample_at(boundary).completed || !tick.read)
			{
				finish(guard_failed);
				return true;
			}
			pbd::match_recording::observation observed{};
			observed.boundary = boundary;
			const auto classified = pbd::match_recording::classify(tick.scene[0], 0, false);
			observed.native_phase = classified.value;
			observed.phase_verified = classified.verified;
			if (!match.lobby.set->record(observed, {}))
			{
				finish(guard_failed);
				return true;
			}
		}

		return false;
	}
};
} // namespace pbd::session_runtime
