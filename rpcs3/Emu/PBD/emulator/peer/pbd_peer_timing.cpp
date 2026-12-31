#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/core/peer/pbd_transport_rows.h"

namespace
{
	void write_throw_break_lookahead(auto& file, u32 index, const auto& peer_lookahead)
	{
		file.write_line([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "throw_break_lookahead")
			        .integer("boundary", index)
			        .integer_array("lookahead", peer_lookahead)
			        .line();
			});
	}

	void write_catch_up(auto& file, u32 index, double smoothed_before, double error)
	{
		file.write_line([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "sync_catchup")
			        .integer("boundary", index)
			        .integer("smoothed_milliticks_before", static_cast<s32>(smoothed_before * 1000))
			        .integer("error_milliticks", static_cast<s32>(error * 1000))
			        .line();
			});
	}

	void write_slew(auto& file, u32 index, double smoothed, s32 remote_milliticks, double error, s64 shift_us)
	{
		file.write_line([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "sync_slew")
			        .integer("boundary", index)
			        .integer("smoothed_milliticks", static_cast<s32>(smoothed * 1000))
			        .integer("remote_milliticks", remote_milliticks)
			        .integer("error_milliticks", static_cast<s32>(error * 1000))
			        .integer("shift_us", static_cast<s32>(shift_us))
			        .line();
			});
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
		sync.adv_ewma = sync.adv_sampled_at ? sync.adv_ewma + (advantage - sync.adv_ewma) / 8.0 : advantage;
		sync.adv_sampled_at = index;
		engine.match_summary.lead(static_cast<s32>(advantage * 1000));
	}
	// Time sync: act on half the difference of the two peers' estimates.
	const bool error_valid = sync.remote_adv_milli && match.peer.rtt.ring_count >= match.peer.rtt.needed;
	sync_error = error_valid ? (sync.adv_ewma - *sync.remote_adv_milli / 1000.0) / 2.0 : 0.0;
	if (index % 60 == 0)
		record_advantage(advantage);
	adjust_timeline(error_valid, sync_error);
}

void pbd::session_runtime::peer_boundary_steps::record_advantage(double advantage)
{
	match.peer.file.write_line([&]
		{
			const s64 slew_pending_us = engine.pacing.slew_us.load(), slewed_us = engine.pacing.slewed_us.load();
			const pbd::transport_rows::lead now{
				.milliticks = static_cast<s32>(advantage * 1000),
				.smoothed_milliticks = static_cast<s32>(match.peer.sync.adv_ewma * 1000),
				.remote_milliticks = match.peer.sync.remote_adv_milli.value_or(0),
				.error_milliticks = static_cast<s32>(sync_error * 1000),
				.slew_pending_us = static_cast<s32>(slew_pending_us),
				.slewed_us = static_cast<s32>(slewed_us),
				.one_way_us = static_cast<u32>(one_way_us),
			};
			return pbd::transport_rows::advantage(index, now);
		});
}

bool pbd::session_runtime::peer_boundary_steps::auto_input_delay()
{
	// Automatic input delay (see delay_opening). Role 0 decides from the round trips of the
	// opening lockstep phase; both peers apply the announced value at the same boundary, still in lockstep. With per-seat
	// delay each role decides its own configured delay and applies it at that boundary.
	if (match.peer.delay.opening != delay_opening::deciding)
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
	const bool decides = match.peer.role == 0 || match.peer.delay.opponent_delay;
	if (decides && !match.peer.delay.announce && index >= decide_at)
		decide_input_delay();
	if (index >= apply_at && match.peer.delay.announce)
		apply_input_delay();
	else if (!session && index >= match.peer.window_begin)
	{
		fail("peer_delay_announce_missing");
		return true;
	}
	return false;
}

bool pbd::session_runtime::peer_boundary_steps::awaits_opening_delay() const
{
	return engine.session.enabled && index >= opening_delay_due && match.peer.delay.opening == delay_opening::deciding &&
	       !match.peer.delay.announce;
}

void pbd::session_runtime::peer_boundary_steps::decide_input_delay()
{
	auto& rtt = match.peer.rtt;
	const u32 samples = std::min<u32>(rtt.ring_count, static_cast<u32>(rtt.ring.size()));
	std::optional<u32> smallest, median;
	if (samples >= rtt.needed)
	{
		// A copy on the stack: this runs in the noexcept boundary, where a failed allocation would end the game over a
		// number that a configured delay does not even use.
		auto sorted = rtt.ring;
		std::sort(sorted.begin(), sorted.begin() + samples);
		smallest = sorted.front();
		median = sorted[samples / 2];
	}
	const u32 decided = match.peer.delay.forced >= 0 ? static_cast<u32>(match.peer.delay.forced) : // a configured delay
	                                                   pbd::set_delay::automatic(smallest, match.peer.delay.allow_auto_zero);
	match.peer.delay.announce = decided + 1;
	match.peer.file.write_line([&]
		{
			return pbd::transport_rows::delay_decided(index, smallest.value_or(0), median.value_or(0), samples, decided);
		});
}

void pbd::session_runtime::peer_boundary_steps::apply_input_delay()
{
	match.peer.delay.input_delay = match.peer.delay.announce - 1;
	if (engine.live_stats)
		engine.live_pub.input_delay(match.peer.delay.input_delay);
	match.peer.delay.opening = delay_opening::decided;
	match.peer.file.write_line([&]
		{
			return pbd::transport_rows::delay_applied(index, match.peer.delay.input_delay,
				match.peer.delay.opponent_delay);
		});
	if (const auto other = match.peer.delay.opponent_delay)
	{
		engine.throw_break.apply_delays(match.peer.role, match.peer.delay.input_delay, *other);
		if (engine.live_stats)
			engine.live_pub.peer_delay(*other + 1);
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

pbd::set_delay::offer pbd::session_runtime::peer_session::delay_offer(bool game_start)
{
	auto& delay = match.peer.delay;
	if (!match.peer.live.enabled || delay.opening == delay_opening::deciding)
		return {};
	// A moved press must meet its copy under the old L. Either PC can decline at the barrier.
	if (engine.throw_break.on)
	{
		const u32 tick = engine.next_index - 1;
		if (!game_start || !engine.next_index || !engine.rows.contains(tick))
			return {};
		for (const auto& port : engine.rows.sample_at(tick).throw_break)
			if (!pbd::throw_break::settled_after(port, tick))
				return {};
		if (delay.opponent_delay && !delay.choice.locked)
		{
			// The last local sample can precede the menu press. Freeze the choice with this segment.
			if (delay.choice.take_menu(delay.input_delay))
				publish_delay_board(match);
			if (delay.choice.pending)
				return set_delay::manual_seat_offer(delay.choice, delay.input_delay, engine.throw_break.peer_lookahead[match.peer.role]);
		}
	}
	const bool manual = delay.choice.manual || delay.choice.pending || (!delay.choice.locked && set_delay::request_waiting());
	return set_delay::propose(delay.samples, delay.input_delay, delay.opponent_delay.has_value(), manual, game_start);
}

// A locked set: once this seat's delay is in effect, the other seat must report the same agreed delay. Counted only; a
// first mismatch is logged.
void pbd::session_runtime::peer_session::check_reported_delay(u32 boundary)
{
	auto& peer = match.peer;
	const u32 reported = peer.delay.remote_reported;
	if (!peer.delay.choice.locked || peer.delay.opening == delay_opening::deciding || reported == peer.delay.input_delay + 1)
		return;
	if (!peer.delay.mismatch++)
	{
		peer.file.write_line([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "peer_delay_mismatch")
			        .integer("boundary", boundary)
			        .integer("agreed", peer.delay.input_delay)
			        .integer("reported", reported - 1)
			        .line();
			});
	}
}

void pbd::session_runtime::peer_session::apply_delay_offer(u32 index, set_delay::offer own, u32 other)
{
	auto& delay = match.peer.delay;
	const auto plan = set_delay::agree(own.code, other, delay.input_delay, delay.opponent_delay.has_value());
	const u32 role = match.peer.role;
	const auto ahead = engine.throw_break.peer_lookahead;
	// A hand change after a round offer belongs to this player. Only L=0 can use a round offer.
	// At a game barrier no sample is accepted between proposing and applying.
	const u32 before = delay.input_delay;
	const bool changed_other = plan.other && plan.other != delay.opponent_delay.value_or(before);
	if (plan.own && (own.manual || !delay.choice.manual))
	{
		delay.input_delay = plan.own;
		if (own.manual)
			delay.choice.pending = 0;
		else
			// A shared increase can stop below this PC's proposal. Its local floor
			// must not promote that rejected part of the increase on the next step.
			delay.floor = std::min(own.floor, plan.own);
	}
	if (delay.remote_reported && delay.remote_reported_at >= index)
		check_reported_delay(index);
	if (!plan.own && !plan.other)
		return;
	if (plan.other && delay.opponent_delay)
		delay.opponent_delay = plan.other;
	if (changed_other)
	{
		delay.reports_from = index;
		if (delay.remote_reported_at < index)
			delay.remote_reported = plan.other + 1;
	}
	// Manual steps can have left D above L. Preserve exactly the L of a stationary seat on both PCs.
	engine.throw_break.apply_delays(role, plan.own ? plan.own : ahead[role], plan.other ? plan.other : ahead[1 - role]);
	refresh_delay_floor(delay, role, engine.throw_break);
	publish_delay_board(match);
	if (match.lobby.set)
		match.lobby.set->throw_break(engine.throw_break.recorded());
	if (engine.live_stats)
	{
		engine.live_pub.input_delay(delay.input_delay);
		if (changed_other)
			engine.live_pub.peer_delay(delay.remote_reported);
	}
	if (before != delay.input_delay)
	{
		++delay.steps;
		engine.match_summary.delay_step(before, delay.input_delay);
	}
	if (before != delay.input_delay || changed_other)
	{
		match.peer.file.write_line([&]
			{
				return pbd::transport_rows::delay_applied(index, delay.input_delay,
					delay.opponent_delay && plan.other ? std::optional<u32>(plan.other) : std::nullopt);
			});
	}
	if (engine.throw_break.peer_lookahead != ahead)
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
	write_slew(match.peer.file, index, sync.adv_ewma, sync.remote_adv_milli.value_or(0), error, shift_us);
}
