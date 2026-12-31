// The tick record at each boundary.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_recorder.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

bool pbd::session_runtime::tick_dispatch::tick_record(bool round_reset, const std::array<be_t<u32>, 2>& scene_now,
	bool soft_mode)
{
	if (engine.checkpoint.tick)
	{
		// Each input entry is a tick boundary. In a fight exactly one battle update separates it from the previous one, which
		// verify_phase checks.
		auto& tick = engine.rows.claim_tick(index);
		tick.round_reset = round_reset;
		tick.lockstep = readiness().phase_lockstep(index);
		if (diagnostic_hooks::ledger_delay(engine) && tick.lockstep && index < engine.rows.lockstep_ticks.size())
			engine.rows.lockstep_ticks.claim(index) = 1;
		tick.scene = {u32{scene_now[0]}, u32{scene_now[1]}};
		tick.session_segment = engine.session.segments.number;
		tick.look_slots = match.lobby.look_slots;
		tick.gate_hold = pbd::fn_hook::gate_hold.load(std::memory_order_acquire);
		tick.frame_counter = pbd::guest_memory::read<u32>(pbd::supported_game::frame_counter);
		if (!tick.frame_counter)
			pbd_session_log.warning("Session: frame counter unreadable at boundary %u.", index);
		tick.read = true;
		tick_recorder record{this_tick(), tick};
		if (record.read_counters(soft_mode))
			return true;
		// Only a step that is no fight step is hashed without its sound and intro state. verify_phase() below tells the two
		// apart by the same counter.
		const bool relaxed_scope =
			engine.round_lifecycle && index > 0 && tick.counted && engine.rows.tick_at(index - 1).counted &&
			tick.battle_counters[battle_counter::inputs_used] != engine.rows.tick_at(index - 1).battle_counters[battle_counter::inputs_used] + 1;
		tick.hash_relaxed = relaxed_scope;
		record.hash_combat(relaxed_scope);
		record.hash_generator(relaxed_scope);
		record.read_clocks();
		record.keep_transition();
		diagnostic_hooks::hash_effects(engine, tick, match.peer.enabled);
		if (record.verify_phase(soft_mode))
			return true;
		record.capture_checkpoint();
		replays().capture_checkpoints(index, tick, row);
	}
	return false;
}
