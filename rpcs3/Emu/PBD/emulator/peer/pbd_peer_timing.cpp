#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"

void pbd::session_runtime::tick_dispatch::sync_timing(session_clock::time_point hold_from, bool lockstep,
	double& one_way_us, double& sync_error)
{
	if (match.peer.sync.remote_boundary_us && match.peer.rtt.ring_count)
	{
		// Half the SMALLEST of the last 32 round trips: the samples include the time a datagram sat in the socket
		// until the next boundary's poll, the smallest has the least of it.
		const u32 n = std::min<u32>(match.peer.rtt.ring_count, 32u);
		u32 smallest = ~u32{0};
		for (u32 k = 0; k < n; k++)
			smallest = std::min(smallest, match.peer.rtt.ring[(match.peer.rtt.ring_count - 1 - k) % match.peer.rtt.ring.size()]);
		one_way_us = smallest / 2.0;
		const u64 now_us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(hold_from.time_since_epoch()).count());
		const double remote_now = match.peer.sync.remote_boundary + (static_cast<double>(now_us - match.peer.sync.remote_boundary_us) + one_way_us) / frame_period_us;
		const double advantage = static_cast<double>(index) - remote_now;
		if (match.peer.sync.adv_sampled_at != index) // one step per boundary: the pass after a correction re-enters with the same index
		{
			match.peer.sync.adv_ewma = match.peer.sync.adv_valid ? match.peer.sync.adv_ewma + (advantage - match.peer.sync.adv_ewma) / 8.0 : advantage;
			match.peer.sync.adv_sampled_at = index;
			engine.match_summary.lead(static_cast<s32>(advantage * 1000));
		}
		match.peer.sync.adv_valid = true;
		// Time sync: act on half the difference of the two peers' estimates.
		const bool error_valid = match.peer.sync.remote_adv_valid && match.peer.rtt.ring_count >= 8;
		const double error = error_valid ? (match.peer.sync.adv_ewma - match.peer.sync.remote_adv_milli / 1000.0) / 2.0 : 0.0;
		sync_error = error;
		if (engine.live_stats)
			engine.live_pub.advantage(match.peer.sync.adv_ewma, error, error_valid);
		if (index % 60 == 0)
		{
			const auto text = fmt::format("{\"type\":\"advantage\",\"boundary\":%u,\"milliticks\":%d,\"smoothed_milliticks\":%d,\"remote_milliticks\":%d,\"error_milliticks\":%d,"
										  "\"slew_pending_us\":%d,\"slewed_us\":%d,\"one_way_us\":%u}\n",
				index, static_cast<s32>(advantage * 1000), static_cast<s32>(match.peer.sync.adv_ewma * 1000), match.peer.sync.remote_adv_milli, static_cast<s32>(error * 1000),
				static_cast<s32>(engine.pacing.slew_us.load()), static_cast<s32>(engine.pacing.slewed_us.load()), static_cast<u32>(one_way_us));
			match.peer.file.write(text.data(), text.size());
		}
		adjust_peer_timeline(error_valid, error, lockstep);
	}
}

bool pbd::session_runtime::tick_dispatch::auto_input_delay()
{
	// Automatic input delay (see peer_state::delay_auto). Role 0 decides from the round trips of the
	// opening lockstep phase; both peers apply the announced value at the same boundary, still in lockstep. With per-seat
	// delay each role decides its own configured delay and applies it at that boundary.
	if (match.peer.delay_auto && !match.peer.delay_applied)
	{
		// Decide early in character select, before fast picks reach the loading barriers.
		const u32 decide_at = engine.session.enabled ? engine.start_index + 30 : match.peer.window_begin > 20 ? match.peer.window_begin - 20 :
		                                                                                                        0;
		const u32 apply_at = engine.session.enabled ? engine.start_index + 40 : match.peer.window_begin > 4 ? match.peer.window_begin - 4 :
		                                                                                                      0;
		if ((match.peer.role == 0 || match.peer.seat_delay) && !match.peer.delay_announce && index >= decide_at)
		{
			const u32 n = std::min<u32>(match.peer.rtt.ring_count, static_cast<u32>(match.peer.rtt.ring.size()));
			u32 decided = std::min<u32>(1, match.peer.delay_auto_max), median = 0, smallest = 0;
			if (n >= 8)
			{
				std::vector<u32> sorted(match.peer.rtt.ring.begin(), match.peer.rtt.ring.begin() + n);
				std::sort(sorted.begin(), sorted.end());
				median = sorted[n / 2];
				smallest = sorted[0];
				// Delay from the smallest round trip plus 4 ms jitter, allowing one predicted tick
				// (docs/design/netcode-time-sync.md).
				const double need = (smallest / 2.0 + 4000.0) / frame_period_us;
				constexpr u32 zero_delay_rtt_bound_us = 50'000;
				decided = match.peer.allow_auto_zero && smallest < zero_delay_rtt_bound_us ? 0 :
				                                                                             static_cast<u32>(std::clamp(static_cast<s32>(std::ceil(need)) - 1, static_cast<s32>(std::min<u32>(1, match.peer.delay_auto_max)), static_cast<s32>(match.peer.delay_auto_max)));
			}
			if (match.peer.delay_forced >= 0)
				decided = static_cast<u32>(match.peer.delay_forced); // a configured delay
			match.peer.delay_announce = decided + 1;
			const auto text = fmt::format("{\"type\":\"input_delay_decided\",\"boundary\":%u,\"rtt_smallest_us\":%u,\"rtt_median_us\":%u,\"samples\":%u,\"input_delay\":%u}\n",
				index, smallest, median, n, decided);
			match.peer.file.write(text.data(), text.size());
		}
		if (index >= apply_at && match.peer.delay_announce)
		{
			match.peer.input_delay = match.peer.delay_announce - 1;
			if (engine.live_stats)
				engine.live_pub.input_delay(match.peer.input_delay);
			match.peer.delay_applied = true;
			// Per seat the line also names the other seat's opening delay, for the set's connection report.
			const auto text = match.peer.seat_delay ?
			                      fmt::format("{\"type\":\"input_delay_applied\",\"boundary\":%u,\"input_delay\":%u,\"opponent_delay\":%u}\n", index,
									  match.peer.input_delay, match.peer.opponent_delay) :
			                      fmt::format("{\"type\":\"input_delay_applied\",\"boundary\":%u,\"input_delay\":%u}\n", index, match.peer.input_delay);
			match.peer.file.write(text.data(), text.size());
			if (match.peer.seat_delay)
			{
				engine.throw_break.apply_delays(match.peer.role, match.peer.input_delay, match.peer.opponent_delay);
				if (engine.live_stats)
					engine.live_pub.peer_delay(match.peer.opponent_delay + 1);
			}
			else
				engine.throw_break.apply_delay(match.peer.input_delay);
			refresh_delay_floor(match.peer, engine.throw_break);
			publish_delay_board(match);
			if (match.lobby.set)
				match.lobby.set->throw_break(engine.throw_break.recorded());
			if (engine.throw_break.on)
			{
				const auto lookahead = fmt::format("{\"type\":\"throw_break_lookahead\",\"boundary\":%u,\"lookahead\":[%u,%u]}\n", index,
					engine.throw_break.peer_lookahead[0], engine.throw_break.peer_lookahead[1]);
				match.peer.file.write(lookahead.data(), lookahead.size());
			}
		}
		else if (index >= (engine.session.enabled ? engine.start_index + 600 : match.peer.window_begin))
		{
			fail("peer_delay_announce_missing");
			return true;
		}
	}
	return false;
}

void pbd::session_runtime::tick_dispatch::adjust_peer_timeline(bool error_valid, double error, bool lockstep)
{
	// A correction longer than two periods loses a vblank for good; a peer 0.8 tick or more behind takes a catch-up
	// frame.
	if (error_valid && index >= engine.start_index + 16 && error <= -0.8 && !lockstep && playback.replay.vblank && index >= match.peer.sync.last_stall + 16)
	{
		engine.pacing.grant();
		match.peer.sync.last_stall = index;
		match.peer.sync.last_catchup = index; // the filter has not absorbed this tick yet; no slew for 16 boundaries
		match.peer.sync.catchups++;
		const auto text = fmt::format("{\"type\":\"sync_catchup\",\"boundary\":%u,\"smoothed_milliticks_before\":%d,\"error_milliticks\":%d}\n",
			index, static_cast<s32>(match.peer.sync.adv_ewma * 1000), static_cast<s32>(error * 1000));
		match.peer.file.write(text.data(), text.size());
	}
	else if (error_valid && index >= engine.start_index + 16 && index >= match.peer.sync.evaluated + 45 && (!match.peer.sync.last_catchup || index >= match.peer.sync.last_catchup + 16) &&
			 engine.pacing.slew_us.load(std::memory_order_acquire) == 0)
	{
		if (std::fabs(error) > 0.12)
		{
			// 0.4 of the error from each peer (0.8 together), at most 0.3 tick per step; the vblank thread spreads the
			// shift over the next frames. Ahead (error > 0): the grid moves later.
			const s64 shift_us = static_cast<s64>(0.4 * std::clamp(error, -0.75, 0.75) * frame_period_us);
			engine.pacing.slew_us.fetch_add(shift_us, std::memory_order_acq_rel);
			match.peer.sync.evaluated = index;
			match.peer.sync.slews++;
			match.peer.sync.requested_us += shift_us;
			const auto text = fmt::format("{\"type\":\"sync_slew\",\"boundary\":%u,\"smoothed_milliticks\":%d,\"remote_milliticks\":%d,\"error_milliticks\":%d,\"shift_us\":%d}\n",
				index, static_cast<s32>(match.peer.sync.adv_ewma * 1000), match.peer.sync.remote_adv_milli, static_cast<s32>(error * 1000), static_cast<s32>(shift_us));
			match.peer.file.write(text.data(), text.size());
		}
		else
			match.peer.sync.evaluated = index >= 30 ? index - 30 : 0; // inside the dead band: look again in 15 boundaries
	}
}
