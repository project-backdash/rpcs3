#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/core/peer/pbd_transport_rows.h"

namespace
{
	void write_throw_break_lookahead(auto& file, u32 index, const auto& peer_lookahead)
	{
		const auto lookahead = pbd::json::object_writer{}
		                           .string("type", "throw_break_lookahead")
		                           .integer("boundary", index)
		                           .integer_array("lookahead", peer_lookahead)
		                           .line();
		file.write(lookahead.data(), lookahead.size());
	}

	void write_catch_up(auto& file, u32 index, double smoothed_before, double error)
	{
		const auto text = pbd::json::object_writer{}
		                      .string("type", "sync_catchup")
		                      .integer("boundary", index)
		                      .integer("smoothed_milliticks_before", static_cast<s32>(smoothed_before * 1000))
		                      .integer("error_milliticks", static_cast<s32>(error * 1000))
		                      .line();
		file.write(text.data(), text.size());
	}

	void write_slew(auto& file, u32 index, double smoothed, s32 remote_milliticks, double error, s64 shift_us)
	{
		const auto text = pbd::json::object_writer{}
		                      .string("type", "sync_slew")
		                      .integer("boundary", index)
		                      .integer("smoothed_milliticks", static_cast<s32>(smoothed * 1000))
		                      .integer("remote_milliticks", remote_milliticks)
		                      .integer("error_milliticks", static_cast<s32>(error * 1000))
		                      .integer("shift_us", static_cast<s32>(shift_us))
		                      .line();
		file.write(text.data(), text.size());
	}
} // namespace

void pbd::session_runtime::peer_boundary_steps::sync_timing()
{
	auto& sync = match.peer.sync;
	if (!sync.remote_boundary_us || !match.peer.rtt.ring_count)
		return;
	one_way_us = match.peer.rtt.smallest_recent() / 2.0;
	const double message_age_us = static_cast<double>(session_us(hold_from) - sync.remote_boundary_us);
	const double remote_now = sync.remote_boundary + (message_age_us + one_way_us) / frame_period_us;
	const double advantage = static_cast<double>(index) - remote_now;
	if (sync.adv_sampled_at != index) // one step per boundary: the pass after a correction re-enters with the same index
	{
		sync.adv_ewma = sync.adv_valid ? sync.adv_ewma + (advantage - sync.adv_ewma) / 8.0 : advantage;
		sync.adv_sampled_at = index;
		engine.match_summary.lead(static_cast<s32>(advantage * 1000));
	}
	sync.adv_valid = true;
	// Time sync: act on half the difference of the two peers' estimates.
	const bool error_valid = sync.remote_adv_valid && match.peer.rtt.ring_count >= match.peer.rtt.needed;
	sync_error = error_valid ? (sync.adv_ewma - sync.remote_adv_milli / 1000.0) / 2.0 : 0.0;
	if (index % 60 == 0)
		record_advantage(advantage);
	adjust_timeline(error_valid, sync_error);
}

void pbd::session_runtime::peer_boundary_steps::record_advantage(double advantage)
{
	const s64 slew_pending_us = engine.pacing.slew_us.load(), slewed_us = engine.pacing.slewed_us.load();
	const pbd::transport_rows::lead now{
		.milliticks = static_cast<s32>(advantage * 1000),
		.smoothed_milliticks = static_cast<s32>(match.peer.sync.adv_ewma * 1000),
		.remote_milliticks = match.peer.sync.remote_adv_milli,
		.error_milliticks = static_cast<s32>(sync_error * 1000),
		.slew_pending_us = static_cast<s32>(slew_pending_us),
		.slewed_us = static_cast<s32>(slewed_us),
		.one_way_us = static_cast<u32>(one_way_us),
	};
	const auto text = pbd::transport_rows::advantage(index, now);
	match.peer.file.write(text.data(), text.size());
}

bool pbd::session_runtime::peer_boundary_steps::auto_input_delay()
{
	// Automatic input delay (see peer_state::delay_state::automatic). Role 0 decides from the round trips of the
	// opening lockstep phase; both peers apply the announced value at the same boundary, still in lockstep. With per-seat
	// delay each role decides its own configured delay and applies it at that boundary.
	if (!match.peer.delay.automatic || match.peer.delay.applied)
		return false;
	// A session decides early in character select, before fast picks reach the loading barriers. Any other run does before
	// prediction begins.
	const auto before_prediction = [&](u32 boundaries)
	{
		return match.peer.window_begin > boundaries ? match.peer.window_begin - boundaries : 0;
	};
	const bool session = engine.session.enabled;
	const u32 decide_at = session ? 30 : before_prediction(20);
	const u32 apply_at = session ? 40 : before_prediction(4);
	const u32 missing_at = session ? 600 : match.peer.window_begin;
	const bool decides = match.peer.role == 0 || match.peer.delay.per_seat;
	if (decides && !match.peer.delay.announce && index >= decide_at)
		decide_input_delay();
	if (index >= apply_at && match.peer.delay.announce)
		apply_input_delay();
	else if (index >= missing_at)
	{
		fail("peer_delay_announce_missing");
		return true;
	}
	return false;
}

void pbd::session_runtime::peer_boundary_steps::decide_input_delay()
{
	auto& rtt = match.peer.rtt;
	const u32 samples = std::min<u32>(rtt.ring_count, static_cast<u32>(rtt.ring.size()));
	std::optional<u32> smallest, median;
	if (samples >= rtt.needed)
	{
		std::vector<u32> sorted(rtt.ring.begin(), rtt.ring.begin() + samples);
		std::sort(sorted.begin(), sorted.end());
		smallest = sorted.front();
		median = sorted[samples / 2];
	}
	const u32 decided = match.peer.delay.forced >= 0 ? static_cast<u32>(match.peer.delay.forced) : // a configured delay
	                                                   pbd::set_delay::automatic(smallest, match.peer.delay.allow_auto_zero);
	match.peer.delay.announce = decided + 1;
	const auto text = pbd::transport_rows::delay_decided(index, smallest.value_or(0), median.value_or(0), samples, decided);
	match.peer.file.write(text.data(), text.size());
}

void pbd::session_runtime::peer_boundary_steps::apply_input_delay()
{
	match.peer.delay.input_delay = match.peer.delay.announce - 1;
	if (engine.live_stats)
		engine.live_pub.input_delay(match.peer.delay.input_delay);
	match.peer.delay.applied = true;
	const auto text = pbd::transport_rows::delay_applied(index, match.peer.delay.input_delay,
		match.peer.delay.per_seat ? std::optional<u32>(match.peer.delay.opponent_delay) : std::nullopt);
	match.peer.file.write(text.data(), text.size());
	if (match.peer.delay.per_seat)
	{
		engine.throw_break.apply_delays(match.peer.role, match.peer.delay.input_delay, match.peer.delay.opponent_delay);
		if (engine.live_stats)
			engine.live_pub.peer_delay(match.peer.delay.opponent_delay + 1);
	}
	else
		engine.throw_break.apply_delay(match.peer.delay.input_delay);
	refresh_delay_floor(match.peer.delay, match.peer.role, engine.throw_break);
	publish_delay_board(match);
	if (match.lobby.set)
		match.lobby.set->throw_break(engine.throw_break.recorded());
	if (engine.throw_break.on)
		write_throw_break_lookahead(match.peer.file, index, engine.throw_break.peer_lookahead);
}

void pbd::session_runtime::peer_boundary_steps::adjust_timeline(bool error_valid, double error)
{
	auto& sync = match.peer.sync;
	if (!error_valid || index < time_sync::adjust_first)
		return;
	// A correction longer than two periods loses a vblank for good; a peer that far behind takes a catch-up frame.
	if (error <= time_sync::catch_up_error && !lockstep && replay_vblank && index >= sync.last_stall + time_sync::catch_up_gap)
	{
		take_catch_up_frame(error);
		return;
	}
	const bool looked_lately = index < sync.evaluated + time_sync::shift_gap;
	const bool caught_up_lately = sync.last_catchup && index < sync.last_catchup + time_sync::catch_up_gap;
	if (looked_lately || caught_up_lately || engine.pacing.slew_us.load(std::memory_order_acquire) != 0)
		return;
	if (std::fabs(error) > time_sync::level_error)
		shift_frames(error);
	else
	{
		// Level enough: look again sooner than after a shift.
		constexpr u32 credit = time_sync::shift_gap - time_sync::level_gap;
		sync.evaluated = index >= credit ? index - credit : 0;
	}
}

void pbd::session_runtime::peer_boundary_steps::take_catch_up_frame(double error)
{
	auto& sync = match.peer.sync;
	engine.pacing.grant();
	sync.last_stall = index;
	sync.last_catchup = index; // the filter has not absorbed this tick yet, so no shift follows at once
	sync.catchups++;
	write_catch_up(match.peer.file, index, sync.adv_ewma, error);
}

// Both peers take their share of the error; the vblank thread spreads the shift over the next frames. Ahead (error > 0):
// the grid moves later.
void pbd::session_runtime::peer_boundary_steps::shift_frames(double error)
{
	auto& sync = match.peer.sync;
	const double shifted_error = std::clamp(error, -time_sync::largest_shifted_error, time_sync::largest_shifted_error);
	const s64 shift_us = static_cast<s64>(time_sync::shift_share * shifted_error * frame_period_us);
	engine.pacing.slew_us.fetch_add(shift_us, std::memory_order_acq_rel);
	sync.evaluated = index;
	sync.slews++;
	sync.requested_us += shift_us;
	write_slew(match.peer.file, index, sync.adv_ewma, sync.remote_adv_milli, error, shift_us);
}
