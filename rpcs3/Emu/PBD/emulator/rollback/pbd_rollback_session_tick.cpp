// The stages of one boundary's tick: the entry stage with its scene, lobby and replay observations, and the input
// stages after it.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

void pbd::session_runtime::tick_dispatch::fail(const char* message)
{
	row.failure = message;
	engine.guard_failure.store(message);
	if (engine.live_stats)
		pbd::live_stats::publish_guard(message);
	pbd_session_log.error("Guard '%s' failed at boundary %u (stage %u).", message, index, engine.stage);
	finish(guard_failed);
}

void pbd::session_runtime::tick_dispatch::soft_fail(const char* message)
{
	if (!row.soft)
		row.soft = message;
}

void pbd::session_runtime::tick_dispatch::handle(bool soft_mode)
{
	if (engine.generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
	{
		fail("emulation_generation_changed");
		return;
	}
	if (pc != stage_pcs[engine.stage])
	{
		fail("unexpected_input_stage");
		return;
	}
	if (pc == pcs[0])
	{
		entry_stage(soft_mode);
		return;
	}
	input_stages(soft_mode);
}

void pbd::session_runtime::tick_dispatch::entry_stage(bool soft_mode)
{
	if (diagnostic_hooks::repeat_entry(*this))
		return;
	row.entry_seen = true;
	if (prepare_battle_clock())
		return;
	engine.battle_clock.tick = index; // battle clock: tick index executing from this boundary (live or re-executed)
	engine.battle_clock.frame_started = false;
	// While a correction replays, the guest's frame-start timestamp is set to the value the original run held at this
	// boundary.
	if (adapt_frame_clock())
		return;
	// This credit serves the next replayed frame; one credit per replayed tick in total.
	if (playback.replay.vblank && engine.correction.active && engine.reexecution.active)
		engine.pacing.grant();
	if (!engine.reexecution.active)
		g_pbd_replay_frame.store(false, std::memory_order_relaxed);
	bool round_reset = false;
	if (read_boundary_input(soft_mode, round_reset))
		return;
	std::array<be_t<u32>, 2> scene_now{};
	const bool scene_read = vm::try_access(pbd::supported_game::scene_address, scene_now.data(), sizeof(scene_now), false);
	if (verify_boundary_scene(scene_read, scene_now, soft_mode))
		return;
	session_scenes(scene_read, scene_now);
	if (advance_native_match())
		return;
	if (lobby_set_observation(scene_read, scene_now))
		return;
	match_replay_observation(scene_read, scene_now);
	if (tick_record(round_reset, scene_now, soft_mode))
		return;
	if (!engine.reexecution.active)
		engine.match_summary.boundary(index, engine.callback_ns, engine.checkpoint.tick && engine.tick_at(index).fight);
	if (correction())
		return;
	if (match.peer.live.enabled && match.lobby.set && !engine.reexecution.active && pbd::fight_timing::requested())
		pbd::fight_timing::samples.forward(engine.generation, index, fight_frame);
	pbd::frame_presentation::mark_input(row.before_counter);
	pbd::frame_presentation::mark_logical(row.before_counter, engine.session.segments.number, !engine.reexecution.active, index, scene_now[0]);
	engine.stage++;
	if (verify_direct_replay())
		return;
	if (verify_spectator_replay())
		return;
	if (control_hold())
		return;
	if (diagnostic_hooks::finish_hold_check(*this))
		return;
	write_boundary_snapshots();
}

void pbd::session_runtime::tick_dispatch::session_scenes(bool scene_read, const std::array<be_t<u32>, 2>& scene_now)
{
	if (engine.session.enabled && !engine.reexecution.active && scene_read)
	{
		playback.match_replay.live.observe_boundary(index, scene_now[0]);
		// A long run of scene 0 is the title screen; both peers read it at the same boundaries and end here.
		if (scene_now[0] == 0u)
		{
			if (engine.session.scene0_since == ~0u)
				engine.session.scene0_since = index;
			else if (index - engine.session.scene0_since >= session_left_vs_boundaries && engine.session.pending_end == collecting)
			{
				engine.session.pending_end = left_vs_mode;
				pbd_session_log.warning("Scene 0 since boundary %u (%u boundaries): the game left VS mode; the session ends.", engine.session.scene0_since, index - engine.session.scene0_since);
				if (match.peer.file)
				{
					const auto text = fmt::format("{\"type\":\"left_vs_mode\",\"boundary\":%u,\"since\":%u}\n", index, engine.session.scene0_since);
					match.peer.file.write(text.data(), text.size());
				}
			}
		}
		else
			engine.session.scene0_since = ~0u;
		// Session mode: a match starts at the first battle-scene boundary and ends when the battle scene is left.
		const bool battle = scene_now[0] == 17u || scene_now[0] == 16u;
		if (battle != engine.session.in_match)
		{
			practice.change_arena();
			engine.session.in_match = battle;
			if (battle)
			{
				engine.session.matches++;
				engine.session.match_start = index;
			}
			if (!battle && playback.replay.fast.active && playback.replay.fast.until_match && engine.session.matches + 1 >= playback.replay.fast.until_match)
				end_replay_fast(engine, playback, index);
			if (!battle && playback.replay.taken && engine.session.pending_end == collecting)
			{
				// A replay whose side was taken has left its recording: it ends with the match that was played.
				engine.session.pending_end = match_ended;
				pbd_session_log.warning("Replay: match %u ended at boundary %u after a side was taken; the replay ends.", engine.session.matches, index);
			}
			if (battle)
				record_match_stage_digest();
			record_match_transition(battle, scene_now);
			if (const char* refusal = engine.throw_break.match_changed(battle))
				fail(refusal);
		}
	}
}

bool pbd::session_runtime::tick_dispatch::lobby_set_observation(bool scene_read,
	const std::array<be_t<u32>, 2>& scene_now)
{
	if (match.lobby.set && match.lobby.set->active() && scene_read)
	{
		using namespace pbd::match_recording;
		observation observed{};
		observed.boundary = index;
		pbd::lobby_set::context context;
		const bool battle = scene_now[0] == 16u || scene_now[0] == 17u;
		u32 player_left = 0, player_right = 0;
		std::array<be_t<s16>, 2> left_result{}, right_result{};
		observed.result_verified = read_word(game_address::actor_pointers[0], player_left) && read_word(game_address::actor_pointers[1], player_right) &&
		                           player_left == game_address::actor(0) && player_right == game_address::actor(1) &&
		                           vm::try_access(player_left + 0x90, left_result.data(), sizeof(left_result), false) &&
		                           vm::try_access(player_right + 0x90, right_result.data(), sizeof(right_result), false) &&
		                           s16{left_result[0]} >= 0 && s16{right_result[0]} >= 0 && s16{left_result[0]} <= 5 && s16{right_result[0]} <= 5;
		if (observed.result_verified)
		{
			observed.score_left = static_cast<u32>(s16{left_result[0]});
			observed.score_right = static_cast<u32>(s16{right_result[0]});
		}
		if (battle)
		{
			read_lobby_battle(observed, context, scene_now);
		}
		else if (match.lobby.battle_seen)
		{
			std::array<u8, 3> winner_bytes{};
			const bool winner_read = vm::try_access(pbd::game_profile::winner_bytes, winner_bytes.data(), winner_bytes.size(), false);
			if (winner_read && winner_bytes == std::array<u8, 3>{1, 0, 1})
				observed.outcome = winner::left;
			else if (winner_read && winner_bytes == std::array<u8, 3>{2, 1, 0})
				observed.outcome = winner::right;
			// A drawn match, classified as the replay path does; the lobby replays it under its own number.
			else if (winner_read && observed.score_left == match.lobby.channel->identity().rounds_per_game &&
					 observed.score_right == observed.score_left)
				observed.outcome = winner::draw;
			else
				observed.result_verified = false;
			observed.native_phase = phase::match_end;
			observed.phase_verified = true;
			pbd_session_log.warning("Lobby native end at boundary %u: players=%x/%x, score=%u/%u, result_verified=%u, winner_read=%u, winner=%u/%u/%u, draw=%u",
				index, player_left, player_right, observed.score_left, observed.score_right, observed.result_verified,
				winner_read, winner_bytes[0], winner_bytes[1], winner_bytes[2], observed.outcome == winner::draw);
		}
		else
		{
			const auto classified = classify(u32{scene_now[0]}, 0, false);
			observed.native_phase = classified.value;
			observed.phase_verified = classified.verified;
		}
		// Replacement is per boundary, including reexecution. Only publish_through consumes the confirmed observation.
		fight_frame = observed.phase_verified && observed.native_phase == phase::fight;
		const bool recorded = match.lobby.set->record(observed, context);
		if (recorded)
			publish_through(engine.published.load(std::memory_order_acquire));
		if (!recorded || !match.lobby.set->healthy())
		{
			pbd_session_log.warning("Lobby native lifecycle refused at boundary %u: reason=%u, phase=%u, result_verified=%u, score=%u/%u, outcome=%u",
				index, static_cast<u32>(match.lobby.set->result_refusal()), static_cast<u32>(observed.native_phase),
				observed.result_verified, observed.score_left, observed.score_right, static_cast<u32>(observed.outcome));
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
	}
	return false;
}

void pbd::session_runtime::tick_dispatch::match_replay_observation(bool scene_read,
	const std::array<be_t<u32>, 2>& scene_now)
{
	if (playback.match_replay.requested && playback.match_replay.attempted && !playback.match_replay.refused && scene_read)
	{
		using namespace pbd::match_recording;
		const bool battle = scene_now[0] == 16u || scene_now[0] == 17u;
		if (playback.match_replay.lifecycle.complete() && battle)
			replay_refuse(index, "fresh_checkpoint_required");
		else if (playback.match_replay.lifecycle.active() && !playback.match_replay.end_pending)
		{
			observation observed{};
			observed.boundary = index;
			read_replay_score(observed);
			if (battle)
			{
				playback.match_replay.battle_seen = true;
				read_match_replay_context();
				u32 pending = ~0u;
				const bool pending_read = read_word(game_address::pending_phase, pending);
				const auto classified = classify(u32{scene_now[0]}, pending, playback.match_replay.lifecycle.round_closed(), playback.match_replay.lifecycle.match_decided());
				observed.native_phase = classified.value;
				observed.phase_verified = pending_read && classified.verified;
			}
			else if (playback.match_replay.battle_seen)
			{
				std::array<u8, 3> winner_bytes{};
				const bool winner_read = vm::try_access(pbd::game_profile::winner_bytes, winner_bytes.data(), winner_bytes.size(), false);
				if (winner_read && winner_bytes == std::array<u8, 3>{1, 0, 1})
					observed.outcome = winner::left;
				else if (winner_read && winner_bytes == std::array<u8, 3>{2, 1, 0})
					observed.outcome = winner::right;
				else if (winner_read && observed.score_left == playback.match_replay.lifecycle.rounds_to_win() &&
						 observed.score_right == observed.score_left)
					observed.outcome = winner::draw;
				else
					observed.result_verified = false;
				observed.native_phase = phase::match_end;
				observed.phase_verified = true;
				playback.match_replay.end = observed;
				playback.match_replay.end_pending = true;
			}
			else
			{
				const auto classified = classify(u32{scene_now[0]}, 0, false);
				observed.native_phase = classified.value;
				observed.phase_verified = classified.verified;
			}
			if (!playback.match_replay.refused && !playback.match_replay.end_pending)
			{
				if (index >= engine.history.match_replay_observed.size())
					replay_refuse(index, "native_timeline_limit");
				else
				{
					// A corrected pass replaces the speculative phase/result before any marker for this update is published.
					engine.history.match_replay_observations[index] = observed;
					engine.history.match_replay_observed[index] = 1;
				}
			}
			replay_publish(engine.published.load(std::memory_order_acquire));
		}
	}
}

// The battle update after this tick's input update runs its latch: the throw break probes record into this tick's row, and
// each port's previous step comes from the row before.
void pbd::session_runtime::tick_dispatch::begin_throw_break_tick()
{
	auto& state = engine.throw_break;
	if (!state.on)
		return;
	// A replay's round jump starts its round with nothing from the rows before, which belong to another point of the game.
	const bool restart = state.restart == index;
	const update_sample* const before = index && !restart && engine.history_contains(index - 1) ? &engine.sample_at(index - 1) : nullptr;
	for (u32 port = 0; port < 2; ++port)
		pbd::throw_break::carry(row.throw_break[port], before ? &before->throw_break[port] : nullptr, index);
	state.executing = index;
	state.side_row = &row == diagnostic_hooks::repeat_sample(engine);
	state.now = engine.reexecution.active ? engine.correction.at : index;
	if (state.playback)
	{
		// A replay or a watched game runs each tick with the setting its recording or its game's controls name there.
		const bool watched = spectator.channel && (!engine.direct_match.enabled() || engine.direct_match.live_inputs());
		const auto value = watched ? spectator.channel->throw_break_setting() : engine.direct_match.throw_break_setting(index);
		state.tech_rolls = value.tech_rolls;
		const bool following = watched || engine.direct_match.follows_recording();
		if (const char* refusal = pbd::throw_break::take_recorded(row.throw_break, before ? &before->throw_break : nullptr, index, value, following))
		{
			pbd_session_log.error("Throw break rule refused at tick %u: L %u/%u from here, %u/%u before.", index, value.lookahead[0],
				value.lookahead[1], before ? u32{before->throw_break[0].lookahead} : 0u, before ? u32{before->throw_break[1].lookahead} : 0u);
			fail(refusal);
		}
	}
}

void pbd::session_runtime::tick_dispatch::input_stages(bool soft_mode)
{
	if (!row.entry_seen || ppu.gpr[1] != row.entry_r1 - 0x110)
	{
		fail("invocation_stack_mismatch");
		return;
	}
	if (read_input_counter(soft_mode))
		return;
	if (pc == pcs[3])
	{
		if (!row.ports[0].injected || !row.ports[1].injected || !row.ports[0].posted || !row.ports[1].posted || ppu.gpr[26] != 2)
		{
			if (!soft_mode)
			{
				fail("incomplete_ordered_ports");
				return;
			}
			soft_fail("incomplete_ordered_ports");
		}
		row.completed = true;
		engine.stage = 0;
		begin_throw_break_tick();
		return;
	}
	const u32 port = engine.stage < 3 ? 0 : 1;
	auto& sample = row.ports[port];
	if (ppu.gpr[26] != port || ppu.gpr[30] != port || ppu.gpr[31] != port ||
		ppu.gpr[28] != game_address::held_masks + 4 * port || ppu.gpr[27] != masks_address + 4 * port)
	{
		fail("port_register_or_output_pointer_mismatch");
		return;
	}
	u32 raw = row.raw[port];
	if (engine.session.enabled && engine.neutral_at(index))
	{
		raw = 0; // session neutral input (see history_state::input_neutral_ticks)
		row.soft = "session_neutral_input";
	}
	if (engine.session.enabled && engine.session.start_skip && index < engine.extent())
	{
		// Applied after the word is frozen, so it must touch only START and SELECT, which the throw break rule keeps from the
		// stock word.
		static_assert(pbd::throw_break::keeps_fight_buttons(pbd::session_start::start_button));
		const u8 bit = static_cast<u8>(1u << port);
		const auto input = pbd::session_start::filter(static_cast<u16>(raw), row.start_phase,
			index > 0 && (engine.history.session_start_suppressed[index - 1] & bit));
		const bool suppress = engine.match_at(index) && input.suppressed;
		if (engine.match_at(index) && (raw & 0x0800))
			raw = input.word;
		if (suppress)
			engine.history.session_start_suppressed[index] |= bit;
		else
			engine.history.session_start_suppressed[index] &= static_cast<u8>(~bit);
	}
	if (pc == pcs[1])
	{
		if (inject_input(port, sample, raw))
			return;
	}
	else
	{
		if (verify_input(port, sample, raw))
			return;
	}
	engine.stage++;
}
