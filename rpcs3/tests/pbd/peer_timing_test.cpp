#include "peer_match_fixture.h"
#include "Emu/PBD/core/display/pbd_live_stats.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"

#include <algorithm>
#include <cmath>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;

namespace
{
	// Both timestamps use the receiver's clock. Sender clock epochs never cross the wire into this estimate.
	double timing_sample(peer_match_fixture& session, u32 own, u32 remote, u64 now_us, u64 arrival_us, u32 rtt_us, s32 remote_adv_milli)
	{
		auto& engine = session.engine();
		auto& match = session.match();
		auto& playback = session.playback();
		match.peer.delay.input_delay = 3;
		match.peer.rtt.ring_count = 8;
		std::fill_n(match.peer.rtt.ring.begin(), 8, rtt_us);
		match.peer.sync = {};
		match.peer.sync.remote_boundary = remote;
		match.peer.sync.remote_boundary_us = arrival_us;
		match.peer.sync.remote_adv_milli = remote_adv_milli;
		playback.replay.vblank = false;
		const auto now = session_clock::time_point(std::chrono::microseconds(now_us));
		bool correction = false;
		auto call = session.make_boundary();
		session_runtime::tick_dispatch tick{call, own, engine.rows.claim_sample(0)};
		// Keep the controller inactive while checking the estimator.
		match.peer.sync.evaluated = own;
		session_runtime::peer_boundary_steps steps{tick, correction};
		steps.hold_from = now;
		steps.sync_timing();
		check(steps.one_way_us == rtt_us / 2.0);
		return steps.sync_error;
	}
} // namespace

PBD_TEST(PbdPeerTiming, BothClocksAgreeAcrossPlayerPings)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	constexpr u32 own = 1500;
	constexpr u64 clock_a = 10'000'000, clock_b = 90'000'000;
	for (u32 rtt = 20'000; rtt <= 260'000; rtt += 1'000)
		for (const u32 period : {frame_period_us, 2 * frame_period_us})
			for (const s32 lead : {-9, 0, 9})
			{
				const u32 transit_ticks = (rtt / 2 + period - 1) / period;
				const u64 age = transit_ticks * period - rtt / 2;
				const u32 other = static_cast<u32>(static_cast<s32>(own) - lead);
				// At half rate the 60 Hz extrapolation adds one excess tick per transit tick to BOTH estimates.
				const double bias = period == frame_period_us ? 0 : -static_cast<double>(transit_ticks);
				const s32 remote_milli = static_cast<s32>((-lead + bias) * 1000);
				const double error_a = timing_sample(session, own, other - transit_ticks, clock_a, clock_a - age, rtt, remote_milli);
				check(std::fabs(session.match().peer.sync.adv_ewma - (lead + bias)) < 0.000001);
				const double error_b = timing_sample(session, other, own - transit_ticks, clock_b, clock_b - age, rtt,
					static_cast<s32>((lead + bias) * 1000));
				check(std::fabs(error_a - lead) < 0.000001 && std::fabs(error_b + lead) < 0.000001,
					"Symmetric transit and equal slower rates cancel from the two-sided error");
			}
}

PBD_TEST(PbdPeerTiming, HalfRateReportRemainsBehindAndGrantsVblanks)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	// Two 30 Hz clocks separated by nine ticks, with 110 ms transit and 23.336 ms since arrival.
	constexpr u64 clock_a = 10'000'000, clock_b = 90'000'000;
	check(std::fabs(timing_sample(session, 1500, 1505, clock_a, clock_a - 23'336, 220'000, 5'000) + 9) < 0.000001);
	check(std::fabs(match.peer.sync.adv_ewma + 13) < 0.000001);
	check(std::fabs(timing_sample(session, 1509, 1496, clock_b, clock_b - 23'336, 220'000, -13'000) - 9) < 0.000001);
	check(std::fabs(match.peer.sync.adv_ewma - 5) < 0.000001);

	// The recorded filtered values at boundary 1680 give -9.0885 ticks of symmetric error.
	match.peer.sync.adv_ewma = -13.017;
	match.peer.sync.remote_adv_milli = 5160;
	const double error = (match.peer.sync.adv_ewma - *match.peer.sync.remote_adv_milli / 1000.0) / 2;
	check(std::fabs(error + 9.0885) < 0.000001);
	playback.replay.vblank = true;
	// A grant changes no tick index, draw-withholding state or scheduled-vblank phase.
	const u32 credits = engine.pacing.credits.load();
	const u64 granted = engine.pacing.granted.load();
	const auto scheduled = engine.pacing.scheduled.load();
	const auto draws = engine.pacing.skip_draws.load();
	const auto slew = engine.pacing.slew_us.load();
	auto call = session.make_boundary();
	for (u32 index = 1441; index < 2081; ++index)
	{
		session_runtime::tick_dispatch tick{call, index, engine.rows.claim_sample(0)};
		bool correction = false;
		session_runtime::peer_boundary_steps{tick, correction}.adjust_timeline(true, error);
	}
	check(match.peer.sync.catchups == 40 && match.peer.sync.slews == 0);
	check(engine.pacing.credits.load() == credits + 40 && engine.pacing.granted.load() == granted + 40);
	check(engine.pacing.scheduled.load() == scheduled && engine.pacing.skip_draws.load() == draws);
	check(engine.pacing.slew_us.load() == slew && engine.next_index == 0);
}

namespace
{
	// One datagram from the other PC through the whole poll: its inputs for ticks first..last and its boundary.
	void poll_inputs(peer_match_fixture& session, u32 first, u32 last, u32 remote_boundary, u32 at)
	{
		peer_message::input_message m;
		m.sync.boundary = remote_boundary;
		for (u32 tick = first; tick <= last; ++tick)
			m.inputs[m.count++] = {tick, 0x0010};
		session.queue_message(m, at);
		check(session.poll(at) && session.match().peer.rx.queue.empty());
	}
} // namespace

PBD_TEST(PbdPeerTiming, AnOlderPathCopyKeepsItsInputButCannotReplaceThePacingReport)
{
	for (const bool older_first : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& peer = session.match().peer;
		for (const bool older : {older_first, !older_first})
		{
			peer_message::input_message packet;
			packet.sync.send_us = older ? 100 : 200;
			packet.sync.boundary = older ? 0 : 1;
			packet.sync.advantage_valid = 1;
			packet.sync.advantage_milli = older ? 2'000 : 0;
			packet.count = 1;
			packet.inputs[0] = {older ? 1u : 0u, static_cast<u16>(older ? 0x20 : 0x10)};
			session.queue_message(packet, older == older_first ? 1 : 2);
			peer.rx.queue.back().backlog = older;
		}
		check(session.poll(1) && peer.rx.queue.empty());
		check(peer.link.last_recv_send_us == 200 && peer.link.last_recv_at_us == (older_first ? 1'002 : 1'001));
		check(!peer.link.last_recv_backlog && peer.sync.remote_adv_milli == 0);
		check(peer.sync.remote_boundary == 1 && peer.sync.remote_boundary_us == peer.link.last_recv_at_us);
		check(session.engine().rows.peer_remote_value[1] == 0x20);
	}
}

PBD_TEST(PbdPeerTiming, AnArrivedBoundaryCountsForLossBeforeItCanSetThePace)
{
	live_stats::block display;
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.live_pub = live_stats::publisher(display);
	engine.live_pub.configure({live_stats::mode_session});
	engine.live_stats = true;
	engine.rows.inputs.resize(512);
	engine.rows.extend(session.playback().match_replay.requested);
	// 300 boundaries have settled once 64 newer ones have come.
	for (u32 i = 0; i < 364; ++i)
	{
		// Packet 8 arrives with input 7 still missing. Packet 9 supplies it. Only packet 17 is lost.
		if (i == 17)
			continue;
		const u32 last = i == 7 ? 6 : i;
		poll_inputs(session, i == 9 ? 7 : i == 18 ? 17 :
													last,
			last, i, i + 1);
		if (i == 8)
			check(session.match().peer.sync.remote_boundary == 7);
	}
	check(live_stats::load(display).loss_permille == 3);
}

// The other PC's boundary moves this PC's pace, so it counts only as far as its inputs have come.
PBD_TEST(PbdPeerTiming, ABoundaryCountsOnlyWithItsInputs)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& sync = match.peer.sync;
	engine.rows.inputs.resize(128);
	engine.rows.extend(session.playback().match_replay.requested);
	poll_inputs(session, 0, 3, 2, 1);
	check(sync.remote_boundary == 2 && sync.remote_boundary_us == 1'001);
	check(!engine.rows.peer_remote_arrival.contains(4), "looking for the next input took an older row's slot");
	// A resend carries an older window than its boundary's; the ticks before it came earlier.
	poll_inputs(session, 0, 1, 4, 2);
	check(sync.remote_boundary == 4 && sync.remote_boundary_us == 1'002);
	poll_inputs(session, 4, 6, ~u32{0}, 3);
	check(sync.remote_boundary == 4, "a boundary without its inputs set the pace");
	// Tick 7 is lost: the ticks after it do not vouch for the boundary until it arrives.
	poll_inputs(session, 8, 9, 9, 4);
	check(sync.remote_boundary == 4 && sync.remote_boundary_us == 1'002);
	poll_inputs(session, 7, 9, 9, 5);
	check(sync.remote_boundary == 9 && sync.remote_boundary_us == 1'005);
}
