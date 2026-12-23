// The correction at a boundary: the replayed interval's close, the peer boundary with its input delay, phase delay
// and timing sync, and the restore of the window.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/emulator/rollback/pbd_phase_input_steps.h"

bool pbd::session_runtime::tick_dispatch::correction()
{
	if (engine.correction.active)
	{
		close_replayed_interval();
		if (!engine.correction.clock.replaying)
		{
			engine.checkpoint.ring[index % engine.checkpoint.ring.size()].clock.clear();
			engine.correction.clock.tick = index;
			engine.correction.clock.recording = true;
		}
		bool roll_trigger = diagnostic_hooks::ledger_trigger(*this);
		if (peer_boundary(roll_trigger))
			return true;
		if (restore_window(roll_trigger))
			return true;
	}
	return false;
}

void pbd::session_runtime::tick_dispatch::close_replayed_interval()
{
	if (engine.correction.clock.replaying)
	{
		// This boundary closes the replayed interval of the previous window tick.
		const auto& journal = engine.checkpoint.ring[engine.correction.clock.replay_tick % engine.checkpoint.ring.size()].clock;
		const u32 slot = engine.correction.clock.replay_tick - (engine.correction.at - engine.correction.depth);
		if (slot < engine.correction.clock.replay_counts.size())
		{
			engine.correction.clock.replay_counts[slot] = engine.correction.clock.cursor;
			engine.correction.clock.journal_sizes[slot] = static_cast<u32>(journal.size());
		}
		engine.correction.clock.mismatches += engine.correction.clock.cursor != journal.size();
		if (engine.reexecution.active)
		{
			engine.correction.clock.replay_tick = index;
			engine.correction.clock.cursor = 0;
		}
		else
		{
			// Boundary T after the corrected window: report replay per tick, then record live again.
			engine.correction.clock.replaying = false;
			// The overlay, summary and journal share the existing correction-end clock read.
			const auto pbd_live_wall_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - engine.correction.begin).count();
			engine.match_summary.correction_end(pbd_live_wall_ns);
			if (engine.live_stats)
				engine.live_pub.correction_end(pbd_live_wall_ns);
			// The RSX published this window's marker hit (lag in frames at the restore, replay progress, time).
			const bool pbd_marker_hit = engine.correction.render.marker_published &&
			                            engine.pacing.marker_hit_slot[engine.correction.render.marker_slot % 8].load(std::memory_order_acquire) == engine.correction.render.marker_slot + 1;
			// The rows are appended piece by piece into the reused row text, so the lists cost no temporary strings.
			auto& text = engine.correction.row_text;
			text.clear();
			fmt::append(text, "{\"type\":\"correction_clock\",\"first_index\":%u,\"journal\":[", engine.correction.at - engine.correction.depth);
			for (u32 i = 0; i < engine.correction.depth; i++)
				fmt::append(text, "%s%u", i ? "," : "", engine.correction.clock.journal_sizes[i]);
			text += "],\"replayed\":[";
			for (u32 i = 0; i < engine.correction.depth; i++)
				fmt::append(text, "%s%u", i ? "," : "", engine.correction.clock.replay_counts[i]);
			fmt::append(text,
				"],\"mismatches\":%u,\"clock_error\":%s}\n"
				"{\"type\":\"correction_end\",\"boundary\":%u,\"clock_mismatches\":%u,\"clock_error\":%s,\"correction_wall_ns\":%u,"
				"\"replay_vblank\":%s,\"virtual_vblanks_granted\":%u,\"virtual_vblanks_posted\":%u,\"virtual_vblanks_pending\":%u,\"virtual_vblanks_notified\":%u,"
				"\"replay_skip_draws\":%s,\"frames_skipped_total\":%u,\"withhold_exact\":%s,\"withhold_flagged_total\":%u,\"withhold_estimated\":%u,\"window_hook_ns\":%u,\"window_hook_by_pc\":[",
				engine.correction.clock.mismatches, json_bool(engine.correction.clock.error),
				index, engine.correction.clock.mismatches, json_bool(engine.correction.clock.error),
				pbd_live_wall_ns,
				json_bool(playback.replay.vblank), engine.pacing.granted.load(), engine.pacing.posted.load(), engine.pacing.credits.load(), 0u,
				json_bool(engine.correction.replay_skip_draws), engine.pacing.frames_skipped.load(),
				json_bool(engine.correction.withhold_exact), engine.correction.withhold_flagged, engine.pacing.markers_missed.load(),
				engine.correction.window.hook_ns + static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - engine.correction.window.scope_start).count()));
			u32 hooks = 0;
			for (const auto& e : engine.correction.window.hook_by_pc)
				if (e[0])
					fmt::append(text, "%s[%u,%u,%u]", hooks++ ? "," : "", e[0], e[1], e[2]);
			fmt::append(text,
				"],\"flip_absorbed\":%u,\"flip_redelivered\":%u,\"flip_dropped\":%u,\"flip_resets\":%u,"
				"\"audio_underruns_begin\":%u,\"audio_underruns\":%u,\"audio_advances_begin\":%u,\"audio_advances\":%u,\"audio_silence_begin\":%u,\"audio_silence\":%u,"
				"\"cid\":%u,\"marker\":%d,\"marker_hit\":%s,\"marker_lag_frames\":%u,\"marker_hit_replayed\":%u,\"marker_hit_after_us\":%d,"
				"\"rsx_ended_end\":%u,\"rsx_skipped_end\":%u,\"rsx_parked_end\":%u,\"handshake_waits\":%u,\"handshake_passed\":%u,\"withheld_at_risk_total\":%u,"
				"\"safe_point_stale_total\":%u,\"expired_withheld_total\":%u,"
				"\"peer_dropped_foreign\":%u,\"peer_endpoint_changes\":%u}\n",
				g_pbd_flip_double_done.load(), g_pbd_flip_redelivered.load(), g_pbd_flip_dropped.load(), g_pbd_flip_resets.load(),
				engine.correction.audio_begin[0], g_pbd_audio_underruns.load(std::memory_order_relaxed),
				engine.correction.audio_begin[1], g_pbd_audio_time_advances.load(std::memory_order_relaxed),
				engine.correction.audio_begin[2], g_pbd_audio_silence_blocks.load(std::memory_order_relaxed),
				match.peer.corrections, engine.correction.render.marker_published ? static_cast<s32>(engine.correction.render.marker_slot) : -1,
				json_bool(pbd_marker_hit), pbd_marker_hit ? engine.pacing.marker_hit_lag[engine.correction.render.marker_slot % 8].load(std::memory_order_relaxed) : 0u,
				pbd_marker_hit ? engine.pacing.marker_hit_replayed[engine.correction.render.marker_slot % 8].load(std::memory_order_relaxed) : 0u,
				pbd_marker_hit ? static_cast<s32>((static_cast<s64>(engine.pacing.marker_hit_ns[engine.correction.render.marker_slot % 8].load(std::memory_order_relaxed)) - static_cast<s64>(engine.correction.render.restore_steady_ns)) / 1000) : -1,
				engine.pacing.frames_ended.load(std::memory_order_acquire), engine.pacing.frames_skipped.load(std::memory_order_relaxed),
				engine.pacing.handshake_parked.load(std::memory_order_acquire), engine.pacing.handshake_waits.load(std::memory_order_relaxed), engine.pacing.handshake_passed.load(std::memory_order_relaxed),
				engine.pacing.frames_withheld_at_risk.load(std::memory_order_relaxed),
				engine.correction.render.safe_point_stale_total, engine.pacing.markers_expired_withheld.load(std::memory_order_relaxed), match.peer.link.dropped_foreign, match.peer.link.endpoint_changes);
			engine.correction.window.open = false;
			engine.correction.file.write(pbd::correction_journal::kind::correction_end, text.data(), text.size());
		}
	}
}

bool pbd::session_runtime::tick_dispatch::peer_boundary(bool& roll_trigger)
{
	return peer_boundary_steps{*this, roll_trigger}.run();
}

void pbd::session_runtime::tick_dispatch::assign_phase_delay(bool lockstep)
{
	phase_input_steps{*this, lockstep}.run();
}

bool pbd::session_runtime::tick_dispatch::restore_window(bool roll_trigger)
{
	// A peer or a ledger corrects at the earliest mismatch it learns; a forced correction at its one boundary.
	const bool learned = match.peer.enabled || diagnostic_hooks::ledger_delay(engine);
	if (!engine.reexecution.active && engine.correction.phase == 0 && (learned ? roll_trigger : index == engine.correction.at))
	{
		// The authoritative inputs for the window are now known; restore the ring entry of the
		// window start in place and re-execute the window with the input script's inputs.
		const auto restore_begin = session_clock::now();
		engine.correction.undo_restore_plan.clear();
		engine.correction.undo_applied = 0;
		engine.correction.undo_excluded = 0;
		engine.correction.undo_pages.clear();
		engine.correction.skip_pages.clear();
		engine.correction.foreign_pages.clear();
		auto& entry = engine.checkpoint.ring[(index - engine.correction.depth) % engine.checkpoint.ring.size()];
		engine.correction.begin = restore_begin;
		engine.correction.audio_begin[0] = g_pbd_audio_underruns.load(std::memory_order_relaxed);
		engine.correction.audio_begin[1] = g_pbd_audio_time_advances.load(std::memory_order_relaxed);
		engine.correction.audio_begin[2] = g_pbd_audio_silence_blocks.load(std::memory_order_relaxed);
		engine.correction.window.scope_start = restore_begin;
		engine.correction.window.hook_ns = 0;
		engine.correction.window.hook_by_pc = {};
		engine.correction.window.open = true;
		wait_correction_renderer();
		wait_correction_locks();
		if (!entry.valid || entry.index != index - engine.correction.depth || (!engine.correction.locks.free && !engine.correction.locks.forced))
		{
			engine.correction.phase = 2;
			write_correction_summary(!entry.valid || entry.index != index - engine.correction.depth ? "ring_entry_missing" : "locks_busy_before_restore");
			// A rolling correction that cannot be accepted would leave a mispredicted tick in history: fail closed.
			if (learned)
			{
				fail("rolling_correction_not_admitted");
				return true;
			}
		}
		else
		{
			if (restore_correction_memory(entry))
				return true;
			rearm_correction_entry(entry);
			start_corrected_execution(entry);
			engine.match_summary.correction(engine.correction.depth);
			match.peer.depth_current = std::max(match.peer.depth_current, engine.correction.depth);
			if (resume_correction_clock(entry))
				return true;
			engine.correction.restore_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - restore_begin).count();
			if (engine.live_stats)
				engine.live_pub.restore(engine.correction.depth, static_cast<s64>(engine.correction.restore_ns));
			write_correction_summary(nullptr);
		}
		return true;
	}
	return false;
}
