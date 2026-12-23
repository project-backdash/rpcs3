#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace
{
	void publish_correction_marker(pbd::replay_pacing::channel& pacing, pbd::session_runtime::correction_state& correction, u32 put)
	{
		const u32 slot = pacing.marker_write.load(std::memory_order_acquire);
		pacing.markers[slot % pacing.markers.size()].store((u64{correction.depth} << 32) | put, std::memory_order_release);
		pacing.marker_write.store(slot + 1, std::memory_order_release);
		correction.withhold_flagged += correction.depth;
		correction.render.marker_slot = slot;
		correction.render.marker_published = true;
	}
} // namespace

void pbd::session_runtime::tick_dispatch::rearm_correction_entry(ring_entry& entry)
{
	engine.previous_held = entry.previous_held;
	engine.consumer_offset = entry.consumer_offset;
	engine.last_fight_index = entry.last_fight_index;
	// Re-execution of tick m records a fresh undo list against the restored state.
	engine.undo.reset_journal(entry);
	engine.undo.tick = entry.index;
	{
		const auto rearm_begin = session_clock::now();
		engine.fault_rearm();
		engine.correction.rearm_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - rearm_begin).count();
	}
}

void pbd::session_runtime::tick_dispatch::start_corrected_execution(const ring_entry& entry)
{
	engine.tick_at(index).rollback_depth = std::max(engine.tick_at(index).rollback_depth, engine.correction.depth);
	row = {};
	engine.update_active = false;
	// The provisional (predicted) row of the window start is replaced by its corrected execution.
	auto& first = engine.sample_at(entry.index);
	first = {};
	first.entry_seen = true;
	first.entry_r1 = ppu.gpr[1];
	first.before_read = true;
	first.before_counter = entry.counter;
	engine.reexecution.index = entry.index;
	if (engine.correction.withhold_exact && engine.correction.replay_skip_draws)
	{
		// Third form (see pbd_replay_pacing.h): everything submitted so far lies below the current PUT position.
		if (const auto render = rsx::get_current_renderer(); render && render->ctrl)
		{
			publish_correction_marker(engine.pacing, engine.correction, static_cast<u32>(render->ctrl->put.load()));
		}
	}
	engine.reexecution.active = true;
	// The window start runs again from its restored state before any session callback names its tick.
	if (pbd::move_observer::armed())
		pbd::move_observer::restored(entry.index);
	diagnostic_hooks::replay_timing(engine, true);
	g_pbd_replay_frame.store(!match.peer.enabled || (engine.correction.withhold_exact && engine.correction.replay_skip_draws), std::memory_order_relaxed);
	engine.pacing.skip_draws.store(engine.correction.replay_skip_draws && !engine.correction.withhold_exact ? 1u : 0u, std::memory_order_relaxed);
	engine.stage = 1;
	engine.correction.clock.cursor = 0;
	engine.correction.clock.replay_tick = entry.index;
	engine.correction.clock.replaying = true;
}

bool pbd::session_runtime::tick_dispatch::resume_correction_clock(const ring_entry& entry)
{
	// Restore the frame-start timestamp for the logical tick that resumes after this callback.
	// See docs/design/netcode-restore-clock.md.
	if (engine.battle_clock.enabled && engine.battle_clock.anchor_set)
	{
		engine.battle_clock.tick = entry.index;
		engine.battle_clock.frame_started = false;
		const u64 logical = engine.battle_clock.anchor + (static_cast<u64>(entry.index) + 1) * engine.battle_clock.freq / 60;
		if (!write_dword(game_address::frame_start_time, logical))
		{
			fail("correction_frame_start_write_failed");
			return true;
		}
		engine.correction.frame_start_adapted = true;
	}
	pbd::ordinary_metrics::rewind_frames(entry.counter);
	pbd::frame_presentation::flip_base.fetch_sub(engine.correction.depth, std::memory_order_release);
	pbd::frame_presentation::mark_input(entry.counter);
	pbd::frame_presentation::mark_logical(entry.counter, engine.session.segments.number, false, entry.index);
	engine.correction.phase = 1;
	if (playback.replay.vblank)
	{
		// The re-executed window start resumes inside the frame that already passed its vblank wait;
		// this credit serves the first replayed frame after it.
		engine.pacing.grant();
	}

	return false;
}
