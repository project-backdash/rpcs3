// The stages of one boundary's tick: the entry stage and the input stages after it.
#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_match_observer.h"
#include "Emu/PBD/core/match/pbd_match_readings.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/rollback/pbd_match_observation.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/System.h"

void pbd::session_runtime::tick_call::fail(const char* message)
{
	row.failure = message;
	pbd_session_log.error("Guard '%s' failed at boundary %u (stage %u).", message, index, engine.stage);
	end_at_guard(message);
}

void pbd::session_runtime::tick_call::soft_fail(const char* message)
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
	if (pc == boundary_pc)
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
	engine.battle_clock.begin_tick(index);
	// While a correction replays, the guest's frame-start timestamp is set to the value the original run held at this
	// boundary.
	if (adapt_frame_clock())
		return;
	// This credit serves the next replayed frame; one credit per replayed tick in total.
	if (playback.replay.vblank && engine.correction.enabled && engine.reexecution.active())
		engine.pacing.grant();
	if (!engine.reexecution.active())
		g_pbd_replay_frame.store(false, std::memory_order_relaxed);
	bool round_reset = false;
	if (read_boundary_input(soft_mode, round_reset))
		return;
	std::array<be_t<u32>, 2> scene_now{};
	bool scene_read;
	if (engine.session.enabled && !engine.reexecution.active())
	{
		const auto& live = engine.session.segments;
		scene_now = {live.last_scene[0], live.last_scene[1]};
		scene_read = live.last_scene_valid;
	}
	else
		scene_read = pbd::guest_memory::read_array(pbd::supported_game::scene_address, scene_now);
	if (verify_boundary_scene(scene_read, scene_now, soft_mode))
		return;
	match_observation seen{this_tick(), playback, practice, scene_now, match_view};
	seen.follow_scene();
	if (advance_native_match())
		return;
	if (seen.observe_set())
		return;
	seen.observe_recording();
	// The checkpoint of this boundary is taken here, before the wait for the other PC's inputs and before a correction, which
	// never reads it. It closes the journals that the correction reads, and what other threads write during the wait
	// belongs to this tick. See docs/design/rollback-memory.md.
	if (tick_record(round_reset, scene_now, soft_mode))
		return;
	if (!engine.reexecution.active())
		engine.match_summary.boundary(index, engine.callback.entry_ns(), engine.checkpoint.tick && engine.rows.tick_at(index).fight);
	if (!practice.enabled && match_indicators::display::enabled(match_indicators::output.token()))
	{
		match_indicators::checkpoint saved{};
		if (engine.checkpoint.tick)
		{
			const auto& tick = engine.rows.tick_at(index);
			saved.scene = tick.scene[0];
			saved.now = tick.battle_counters[battle_counter::updates];
			saved.usable = tick.read && tick.counted && !tick.round_reset && tick.combat_read;
			if (const auto* kept = engine.session.combat_history.find(index))
			{
				saved.actors = &kept->r0;
				saved.mode = bytes::be32(kept->r1.data());
			}
		}
		match_observer::boundary(ppu, engine.generation, index, engine.rows.published.load(std::memory_order_acquire),
			engine.checkpoint.tick ? &saved : nullptr);
	}
	if (correction())
		return;
	if (match.peer.live.enabled && match.lobby.set && !engine.reexecution.active() && pbd::fight_timing::requested())
		pbd::fight_timing::samples.forward(engine.generation, index, seen.fight_frame);
	pbd::frame_presentation::mark_input(row.before_counter);
	pbd::frame_presentation::mark_logical(row.before_counter, engine.session.segments.number, !engine.reexecution.active(), index, scene_now[0]);
	engine.stage++;
	if (verify_direct_replay())
		return;
	if (verify_spectator_replay())
		return;
	if (diagnostic_hooks::hold_main_thread(*this))
		return;
	diagnostic_hooks::write_snapshots(*this);
}

// The battle update after this tick's input update runs its latch: the throw break probes record into this tick's row, and
// each port's previous step comes from the row before.
void pbd::session_runtime::tick_dispatch::begin_throw_break_tick()
{
	auto& state = engine.throw_break;
	if (!state.on)
		return;
	const update_sample* const before = index && engine.rows.contains(index - 1) ? &engine.rows.sample_at(index - 1) : nullptr;
	const bool battle = !engine.session.enabled || engine.rows.match_at(index);
	const u32 history = pbd::throw_break::history_start(state.playback, battle, index, match.peer.confirmation.segment_first);
	// A verified peer menu has no battle step to read ahead. Carry the history as usual, but
	// leave no probe armed to hold a final lockstep input out of the confirmed prefix.
	if (state.peer && !battle && engine.session.segments.last_scene_valid)
		state.executing.reset();
	else
		state.executing = index;
	state.side_row = &row == diagnostic_hooks::repeat_sample(engine);
	state.now = engine.reexecution.active() ? engine.correction.window.at() : index;
	for (u32 port = 0; port < 2; ++port)
	{
		auto& record = row.throw_break[port];
		pbd::throw_break::carry(record, before ? &before->throw_break[port] : nullptr, index, history);
		if (state.peer || state.playback)
			pbd::throw_break::retain_comparison(record, index, [&](u32 source) -> std::optional<u16>
				{
					u16 word = row.raw[port];
					if (state.peer && port != match.peer.role)
					{
						if (engine.rows.peer_remote_arrival[source] < 0 || !readiness().usable(source, state.now))
							return {};
						word = engine.rows.peer_remote_value[source];
					}
					return static_cast<u16>(pbd::pad_bits::mapped_mask(word));
				});
	}
	if (state.playback)
	{
		// A replay or a watched game runs each tick with the setting its recording or its game's controls name there.
		const bool watched = follows_live_match(engine.direct_match, spectator);
		const auto value = watched ? spectator.channel->throw_break_setting() : engine.direct_match.throw_break_setting(index);
		state.tech_rolls = value.tech_rolls;
		const bool following = watched || engine.direct_match.follows_recording();
		if (const char* refusal = pbd::throw_break::take_recorded(row.throw_break, before ? &before->throw_break : nullptr, value, following))
		{
			pbd_session_log.error("Throw break rule refused at tick %u: L %u/%u from here, %u/%u before.", index, value.lookahead[0],
				value.lookahead[1], before ? u32{before->throw_break[0].lookahead} : 0u, before ? u32{before->throw_break[1].lookahead} : 0u);
			fail(refusal);
		}
		else if (watched && !value.any())
			state.executing.reset();
	}
}

void pbd::session_runtime::tick_dispatch::input_stages(bool soft_mode)
{
	if (!row.entry_seen || ppu.gpr[1] != row.entry_r1 - 0x110)
	{
		fail("invocation_stack_mismatch");
		return;
	}
	tick_input words{this_tick(), pc, playback, practice, spectator};
	if (words.read_input_counter(soft_mode))
		return;
	if (pc == tick_complete_pc)
	{
		if (!row.ports[0].injected_r3 || !row.ports[1].injected_r3 || !row.ports[0].posted || !row.ports[1].posted || ppu.gpr[26] != 2)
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
	if (engine.session.enabled && engine.rows.neutral_at(index))
	{
		raw = 0; // session neutral input (see tick_rows::input_neutral_ticks)
		row.soft = "session_neutral_input";
	}
	// Practice replaces the scripted word at injection and keeps exactly that word for verification and replay.
	if (!practice.enabled && engine.session.enabled && engine.session.start_skip && index < engine.rows.extent())
	{
		// Applied after the word is frozen, so it must touch only START and SELECT, which the throw break rule keeps from the
		// stock word.
		static_assert(pbd::throw_break::keeps_fight_buttons(pbd::pad_bits::start));
		const u8 bit = static_cast<u8>(1u << port);
		const auto input = pbd::session_start::filter(static_cast<u16>(raw), row.start_phase,
			index > 0 && (engine.rows.session_start_suppressed[index - 1] & bit), engine.rows.match_at(index));
		raw = input.word;
		if (input.suppressed)
			engine.rows.session_start_suppressed.claim(index) |= bit;
		else
			engine.rows.session_start_suppressed.claim(index) &= static_cast<u8>(~bit);
	}
	if (pc == input_load_pc)
	{
		if (words.inject_input(port, sample, raw))
			return;
	}
	else
	{
		if (words.verify_input(port, sample, raw))
			return;
	}
	engine.stage++;
}
