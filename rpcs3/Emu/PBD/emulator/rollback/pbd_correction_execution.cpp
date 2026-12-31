#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_match_observer.h"
#include "Emu/PBD/emulator/rollback/pbd_correction_steps.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/PBD/emulator/session/pbd_ordinary_metrics.h"
#include "Emu/RSX/RSXThread.h"

void pbd::session_runtime::prepare_replayed_frames(replayed_frames frames, pbd::replay_pacing::channel& pacing, bool online)
{
	g_pbd_replay_frame.store(!online || frames == replayed_frames::withheld, std::memory_order_relaxed);
	pacing.skip_draws.store(frames == replayed_frames::skipped ? 1u : 0u, std::memory_order_relaxed);
}

void pbd::session_runtime::mark_replayed_frames(correction_state& correction, pbd::replay_pacing::channel& pacing, u32 count)
{
	const auto renderer = rsx::get_current_renderer();
	if (correction.frames != replayed_frames::withheld || !renderer || !renderer->ctrl)
		return;
	// Everything submitted so far lies below the current PUT position.
	const u32 put = renderer->ctrl->put.load();
	const u32 slot = pacing.marker_write.load(std::memory_order_acquire);
	pacing.markers[slot % pacing.markers.size()].store((u64{count} << 32) | put, std::memory_order_release);
	pacing.marker_write.store(slot + 1, std::memory_order_release);
	correction.withhold_flagged += count;
	correction.marker.slot = slot;
	correction.marker.published = true;
}

void pbd::session_runtime::correction_steps::rearm_entry(ring_entry& entry, restore_report& report)
{
	engine.carried = entry.carried;
	// Re-execution of tick m records a fresh undo list against the restored state.
	report.rearm_ns = engine.writes.resume_tick(entry.index, &entry);
}

void pbd::session_runtime::correction_steps::start_execution(const ring_entry& entry)
{
	auto& tick = engine.rows.claim_tick(index);
	tick.rollback_depth = std::max(tick.rollback_depth, engine.correction.window.depth());
	row = {};
	engine.update_active = false;
	// Replace the provisional row. Stage 1 resumes after the entry's phase read, so the corrected
	// Start press uses the same verified (or unreadable) phase as the original tick.
	auto& first = engine.rows.claim_sample(entry.index);
	first = {.entry_seen = true,
		.before_read = !entry.carried.consumer_unread,
		.counter_gap = entry.carried.consumer_unread,
		.before_counter = entry.counter,
		.entry_r1 = ppu.gpr[1],
		.start_phase = first.start_phase};
	mark_replayed_frames(engine.correction, engine.pacing, engine.correction.window.depth());
	engine.reexecution.begin(entry.index);
	// The window start runs again from its restored state before any session callback names its tick.
	pbd::match_observer::restored(entry.index);
	if (pbd::move_observer::armed())
		pbd::move_observer::restored(entry.index);
	prepare_replayed_frames(engine.correction.frames, engine.pacing, match.peer.enabled);
	engine.stage = 1;
	engine.correction.window.start();
}

bool pbd::session_runtime::correction_steps::resume_clock(const ring_entry& entry)
{
	// Restore the frame-start timestamp for the logical tick that resumes after this callback.
	// See docs/design/netcode-restore-clock.md.
	if (engine.battle_clock.running())
	{
		engine.battle_clock.begin_tick(entry.index);
		if (!engine.battle_clock.write_frame_start(entry.index))
		{
			fail("correction_frame_start_write_failed");
			return false;
		}
	}
	pbd::ordinary_metrics::rewind_frames(entry.counter);
	pbd::frame_presentation::flip_base.fetch_sub(engine.correction.window.depth(), std::memory_order_release);
	pbd::frame_presentation::mark_input(entry.counter);
	pbd::frame_presentation::mark_logical(entry.counter, engine.session.segments.number, false, entry.index);
	if (replay_vblank)
	{
		// The re-executed window start resumes inside the frame that already passed its vblank wait;
		// this credit serves the first replayed frame after it.
		engine.pacing.grant();
	}

	return true;
}
