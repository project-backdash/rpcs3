// The tick record at each boundary, and the measured hold of the owner at one tick.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

bool pbd::session_runtime::tick_dispatch::tick_record(bool round_reset, const std::array<be_t<u32>, 2>& scene_now,
	bool soft_mode)
{
	if (engine.checkpoint.tick)
	{
		// Each input entry is a tick boundary: exactly one battle update must separate it
		// from the previous boundary. Anything else fails closed.
		auto& tick = engine.tick_at(index);
		const bool round_cut = std::exchange(playback.replay.round_reconstructed, false);
		tick.round_reset = round_reset || round_cut;
		tick.lockstep = phase_lockstep(index);
		if (diagnostic_hooks::ledger_delay(engine) && tick.lockstep && index < engine.history.lockstep_ticks.size())
			engine.history.lockstep_ticks[index] = 1;
		tick.scene = {u32{scene_now[0]}, u32{scene_now[1]}};
		tick.session_segment = engine.session.segments.number;
		tick.look_slots = match.lobby.look_slots;
		tick.gate_hold = pbd::fn_hook::gate_hold.load(std::memory_order_acquire);
		read_word(pbd::supported_game::frame_counter, tick.frame_counter);
		if (read_tick_counters(tick, soft_mode))
			return true;
		// Phase-aware hash scope: the non-fight relaxation applies only under the round lifecycle,
		// decided from the same frame-counter rule the phase classification uses below.
		const bool relaxed_scope = engine.round_lifecycle && (round_cut ||
																 (index > engine.start_index && engine.tick_at(index - 1).read &&
																	 tick.battle_counters[1] != engine.tick_at(index - 1).battle_counters[1] + 1));
		tick.hash_relaxed = relaxed_scope;
		hash_tick_combat(tick, relaxed_scope);
		hash_tick_generator(tick, relaxed_scope);
		if (verify_tick_phase(tick, round_cut, soft_mode))
			return true;
		capture_tick_checkpoint(tick);
		capture_replay_checkpoints(tick);
	}
	return false;
}

bool pbd::session_runtime::tick_dispatch::control_hold()
{
	// The hold serves only measured runs, so a player's game (PBD_MEASUREMENT=0) is never held.
	if (engine.checkpoint.tick && (index == engine.checkpoint.tick_hold_index || index == engine.checkpoint.tick_hold_index + 1) &&
		diagnostic_hooks::hold_allowed(engine) && pbd::session_mode::measured())
	{
		// One-tick control boundary: the owner stops holding no VM lock, and release lets exactly the next battle
		// update run.
		auto& tick = engine.tick_at(index);
		tick.held = true;
		vm::temporary_unlock(ppu);
		// A diagnostic build captures the tick write set, owner context and lock ownership around the hold; pages that
		// change while the owner is held were written by someone else.
		diagnostic_hooks::hold_probe(*this, "before");
		const auto held_from = session_clock::now();
		while (session_clock::now() - held_from < std::chrono::milliseconds(engine.checkpoint.tick_hold_ms) &&
			   !(ppu.state & (cpu_flag::exit + cpu_flag::req_exit)))
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		tick.hold_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - held_from).count();
		diagnostic_hooks::hold_probe(*this, "after");
		if (diagnostic_hooks::restore_hold_origin(*this))
			return true;
	}
	return false;
}
