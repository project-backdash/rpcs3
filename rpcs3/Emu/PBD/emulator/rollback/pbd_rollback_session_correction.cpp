// The correction at a boundary: the end of the last window, the peer boundary, which finds a wrong prediction, and the
// restore of the next window.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_correction_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/emulator/session/pbd_upstream_counters.h"

bool pbd::session_runtime::tick_dispatch::correction()
{
	if (!engine.correction.enabled)
		return false;
	correction_steps steps{this_tick(), playback.replay.vblank};
	steps.close_window();
	bool roll_trigger = diagnostic_hooks::ledger_trigger(*this);
	return peer_boundary(roll_trigger) || steps.restore_window(roll_trigger);
}

void pbd::session_runtime::correction_steps::close_window()
{
	auto& correction = engine.correction;
	if (!correction.window.close(learned()))
		return;

	// The match summary and the journal share this clock read.
	const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - correction.begin);
	engine.match_summary.correction_end(elapsed.count());
	if (match.peer.enabled && match.peer.live.enabled && engine.session.in_match && elapsed.count() >= 0)
		match.peer.delay.samples.replays.completed(correction.window.depth(), correction.restore_ns, static_cast<u64>(elapsed.count()));
	if (!correction.file)
		return;
	correction.file.write(completed_window(correction, engine.pacing, counters(), replay_vblank, static_cast<u64>(elapsed.count())));
}

pbd::correction_journal::window_record pbd::session_runtime::completed_window(const correction_state& correction,
	const pbd::replay_pacing::channel& pacing, correction_counters counts, bool replay_vblank, u64 wall_ns)
{
	const auto& marker = correction.marker;
	const auto slot = marker.slot % pacing.marker_hit_slot.size();
	// The renderer publishes the slot after it fills in the lag, progress and timestamp.
	const bool hit = marker.published && pacing.marker_hit_slot[slot].load(std::memory_order_acquire) == marker.slot + 1;
	const auto relaxed = std::memory_order_relaxed;
	correction_journal::window_record record{};
	record.boundary = counts.boundary;
	record.wall_ns = wall_ns;
	record.replay_vblank = replay_vblank;
	record.granted = pacing.granted.load();
	record.posted = pacing.posted.load();
	record.pending = pacing.credits.load();
	record.replay_skip_draws = correction.frames != replayed_frames::drawn;
	record.skipped = pacing.frames_skipped.load();
	record.withhold_exact = correction.frames == replayed_frames::withheld;
	record.flagged = correction.withhold_flagged;
	record.estimated = pacing.markers_missed.load();
	record.hook_ns = correction.callbacks.total_ns();
	record.hooks = correction.callbacks.by_address();
	record.absorbed = g_pbd_flip_double_done.load();
	record.redelivered = g_pbd_flip_redelivered.load();
	record.dropped = g_pbd_flip_dropped.load();
	record.resets = g_pbd_flip_resets.load();
	record.underruns_begin = correction.audio_begin[0];
	record.underruns = g_pbd_audio_underruns.load(relaxed);
	record.advances_begin = correction.audio_begin[1];
	record.advances = g_pbd_audio_time_advances.load(relaxed);
	record.silence_begin = correction.audio_begin[2];
	record.silence = g_pbd_audio_silence_blocks.load(relaxed);
	record.cid = counts.corrections;
	record.marker = marker.published ? static_cast<s32>(marker.slot) : -1;
	record.marker_hit = hit;
	record.hit_after_us = -1;
	if (hit)
	{
		record.lag_frames = pacing.marker_hit_lag[slot].load(relaxed);
		record.hit_replayed = pacing.marker_hit_replayed[slot].load(relaxed);
		const auto when = static_cast<s64>(pacing.marker_hit_ns[slot].load(relaxed));
		record.hit_after_us = static_cast<s32>((when - static_cast<s64>(marker.restore_steady_ns)) / 1000);
	}
	record.ended = pacing.frames_ended.load(std::memory_order_acquire);
	record.skipped_end = pacing.frames_skipped.load(relaxed);
	record.parked = pacing.handshake_parked.load(std::memory_order_acquire);
	record.waits = pacing.handshake_waits.load(relaxed);
	record.passed = pacing.handshake_passed.load(relaxed);
	record.at_risk = pacing.frames_withheld_at_risk.load(relaxed);
	record.expired = pacing.markers_expired_withheld.load(relaxed);
	record.foreign = counts.foreign;
	record.endpoint_changes = counts.endpoint_changes;
	return record;
}

bool pbd::session_runtime::tick_dispatch::peer_boundary(bool& roll_trigger)
{
	return peer_boundary_steps{*this, roll_trigger}.run();
}

// Why this restore cannot start; null when it can.
const char* pbd::session_runtime::correction_steps::restore_refusal(const ring_entry& entry) const
{
	if (!entry.valid || entry.index != engine.correction.window.first())
		return "ring_entry_missing";
	if (!engine.correction.locks.free && !engine.correction.locks.forced)
		return "locks_busy_before_restore";
	return nullptr;
}

void pbd::session_runtime::correction_steps::start_record(session_clock::time_point restore_begin)
{
	auto& correction = engine.correction;
	correction.undo.clear();
	correction.begin = restore_begin;
	correction.audio_begin[0] = g_pbd_audio_underruns.load(std::memory_order_relaxed);
	correction.audio_begin[1] = g_pbd_audio_time_advances.load(std::memory_order_relaxed);
	correction.audio_begin[2] = g_pbd_audio_silence_blocks.load(std::memory_order_relaxed);
	correction.callbacks.restart(restore_begin);
}

bool pbd::session_runtime::correction_steps::restore_window(bool roll_trigger)
{
	auto& window = engine.correction.window;
	const bool due = window.ready() && (learned() ? roll_trigger : index == window.at());
	if (!due)
		return false;

	// The first wrong prediction sets the restore point. Later ticks can still need predictions on this pass.
	const auto restore_begin = session_clock::now();
	start_record(restore_begin);
	restore_report report;
	note_renderer(report);
	wait_locks();
	auto& entry = engine.checkpoint.ring[window.first() % engine.checkpoint.ring.size()];
	if (const char* const refusal = restore_refusal(entry))
	{
		window.stop();
		write_summary(report, refusal);
		// Without its correction, the mispredicted tick would stay in the history of a peer game: end the run.
		if (learned())
			fail(refusal);
		return true;
	}
	if (!restore_memory(entry, report))
		return true;
	rearm_entry(entry, report);
	start_execution(entry);
	engine.match_summary.correction(window.depth());
	match.peer.prediction.depth_current = std::max(match.peer.prediction.depth_current, window.depth());
	if (!resume_clock(entry))
		return true;
	report.restore_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - restore_begin).count();
	engine.correction.restore_ns = report.restore_ns;
	if (engine.live_stats)
		engine.live_pub.restore(window.depth());
	write_summary(report, nullptr);
	return true;
}
