// The end of a boundary's tick: which rows are confirmed now, and whether the run ends with this one.
#include "stdafx.h"
#include "Emu/PBD/core/peer/pbd_peer_inputs.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/peer/pbd_peer_session.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/rollback/pbd_row_records.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"

void pbd::session_runtime::boundary::complete_row(u32 index, update_sample& row)
{
	if (row.completed || row.failure)
	{
		engine.update_active = false;
		if (engine.reexecution.active() && engine.correction.enabled)
		{
			complete_corrected_row(row);
		}
		else if (engine.reexecution.active())
		{
			// A diagnostic repeat of one tick, compared with its first execution and never published.
			diagnostic_hooks::compare_repeat(engine, row);
			engine.reexecution.end();
			engine.pacing.skip_draws.store(0u, std::memory_order_relaxed);
		}
		else
		{
			complete_live_row(index, row);
		}
	}
}

void pbd::session_runtime::boundary::complete_corrected_row(update_sample& row)
{
	write_corrected_row(engine.configuration, engine.correction, engine.pacing, engine.reexecution.index(), row);
	if (engine.host_timing.enabled && row.completed)
		engine.host_timing.replayed_ticks++;
	if (row.completed && engine.reexecution.index() + 1 < engine.correction.window.at())
	{
		engine.reexecution.advance();
		engine.rows.claim_sample(engine.reexecution.index()) = {}; // Provisional row replaced by the next corrected execution.
	}
	else
	{
		// Another remote word can still be missing. Publish only the prefix that cannot change.
		engine.reexecution.end();
		engine.pacing.skip_draws.store(0u, std::memory_order_relaxed);
		engine.correction.window.finish_ticks();
		if (row.completed)
			confirmed().publish_through(corrected_rows_end());
		replays().complete_takeover_bridge(row);
	}
}

// The first row that the corrected window does not make final.
u32 pbd::session_runtime::boundary::corrected_rows_end()
{
	const auto& window = engine.correction.window;
	// The window's first row ran again with every word usable at the correction's boundary, but a peer row is final only
	// once it is confirmed: its own word, or a word its remote fighter read ahead, may still be predicted.
	if (match.peer.enabled)
		return peer_inputs::corrected_end(window.first(), readiness().first_unconfirmed(window.at()));
	if (diagnostic_hooks::ledger_delay(engine))
		return window.first() + 1;
	return window.at();
}

// Whether a row can no longer change when it first completes. A peer row is final when it ran with received input; one
// that ran with a prediction waits for the boundary that confirms it.
bool pbd::session_runtime::boundary::final_at_once(u32 index)
{
	if (match.peer.enabled)
		return index < match.peer.window_begin ||
		       diagnostic_hooks::past_peer_window(diagnostic_hooks::peer_window_end(engine), match.peer.prediction.arrival_delay, index);
	if (diagnostic_hooks::ledger_delay(engine))
		return !diagnostic_hooks::ledger_provisional(engine, index);
	const auto& window = engine.correction.window;
	return !engine.correction.enabled || !window.ready() || !window.contains(index);
}

void pbd::session_runtime::boundary::publish_live_stats(u32 index, const update_sample& row)
{
	engine.live_pub.boundary();
	engine.live_pub.match(!engine.session.enabled || (engine.rows.contains(index) && engine.rows.match_at(index)));
	engine.live_pub.pace(index, session_us(), match.peer.enabled && row.completed && engine.checkpoint.tick && engine.rows.tick_at(index).fight);
}

void pbd::session_runtime::boundary::complete_live_row(u32 index, update_sample& row)
{
	if (practice.enabled && row.completed)
		practice.completed_input(index, engine.session.in_match, row.raw);
	engine.next_index = index + 1;
	// The rollback depth this PC reports to the other seat covers the current and the previous 120 boundaries.
	if (match.peer.delay.opponent_delay && ++match.peer.prediction.depth_window >= 120)
	{
		match.peer.prediction.depth_previous = std::exchange(match.peer.prediction.depth_current, 0u);
		match.peer.prediction.depth_window = 0;
	}
	if (engine.host_timing.enabled && row.completed)
		write_host_timing(engine.host_timing, engine.correction, engine.writes, engine.next_index, match.peer.prediction, false);
	if (engine.live_stats)
		publish_live_stats(index, row);
	// A prediction waits for its confirmation; a measured game also records it.
	if (final_at_once(index))
		confirmed().publish_through(index + 1);
	else
		write_predicted_row(engine.configuration, engine.correction, index, row);
	if (match.peer.enabled && row.completed && index + 1 == engine.rows.extent())
	{
		write_peer_end(engine.rows, engine.pacing, match.peer);
		// The other peer may still hold at this last lockstep boundary and nothing later carries it, so repeat the
		// final datagram for 50 ms.
		for (u32 k = 0; k < 10; k++)
		{
			peer().send(index);
			const memory_wait away{ppu};
			match.peer.link.wait_between_notices(std::chrono::milliseconds(5));
		}
	}
	if (row.completed)
		end_after(index);
}

// Ends the run here when this completed tick is its last one, or when the player has asked for the end.
void pbd::session_runtime::boundary::end_after(u32 index)
{
	if (!engine.rows.practice_continuous && index + 1 == engine.rows.extent())
		finish(update_limit);
	// A controlled replay's input script runs past the recording for a taken side; untouched, it ends where the recording does.
	else if (const u32 end = diagnostic_hooks::replay_end_index(engine); end && !playback.replay.taken && index + 1 >= end)
		finish(update_limit);
	// Graceful player stop: the records are written exactly as after a completed input script.
	else if (index % 16 == 0 && engine.stop_file.written())
		finish(user_stopped);
	// An end asked for in game (the Start + Select hold) or by leaving VS mode ends the same way.
	else if (engine.session.pending_end != collecting)
		finish(engine.session.pending_end);
}
