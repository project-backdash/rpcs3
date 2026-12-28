#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/session/pbd_segment_agreement.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;

// Both games take the larger frame counter at a scene change, so the other PC's must be one this game could have reached.
PBD_TEST(PbdSegmentBarrier, ASegmentRefusesAFrameCounterOutOfReach)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& segments = engine.session.segments;
	constexpr u32 scene = 9, counter = 0x80000100;
	auto call = session.make_boundary();
	segments.scene = scene;
	segments.counter = counter;
	segments.peer.slot(1) = {.number = 1, .index = 1, .scene = scene, .counter = counter + 2};
	call.segments().peer_segment_ready(1, 1);
	check(!match.peer.fault);
	segments.peer.slot(1).counter = ~u32{0};
	check(!call.segments().peer_segment_ready(1, 1) && std::string_view(match.peer.fault) == "session_segment_counter_invalid");
}

// A generator that could not be written is no synchronized one.
PBD_TEST(PbdSegmentBarrier, ASceneWhoseGeneratorCannotBeSetSaysSo)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.session.seed_set = true;
	auto call = session.make_boundary();
	// The fixture maps no guest memory where the game keeps its generator.
	check(!call.segments().reseed_menu_scene(5, 8) && !engine.session.generator_syncs);
	check(call.segments().reseed_menu_scene(5, supported_game::scene::round_play), "a fight's generator is the game's own");
}

// The other PC read its game where this one could not.
PBD_TEST(PbdSegmentBarrier, AStateThatCannotBeReadIsNoDifference)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& digests = session.engine().session.digests;
	auto call = session.make_boundary();
	// The fixture maps no guest memory where the game keeps these.
	digests.segment.receive(4, 0x12345678);
	check(!call.segments().take_segment_digest(3) && !digests.segment.number && !digests.mismatch());
	std::string listing;
	digests.options.receive(digests.start_options_seq, 0x12345678);
	check(!call.segments().record_start_digest(listing) && !digests.options.number && !digests.mismatch());
	check(!session.match().peer.fault);
}

// The other PC's reports of the last frames before a scene change wait here while its inputs for them are missing.
PBD_TEST(PbdSegmentBarrier, AReportThatWaitsIsComparedBeforeItsSceneEnds)
{
	constexpr u32 segment = 5, here = 1080, ticks = 6;
	enum class report
	{
		none,
		equal,
		different
	};
	const auto state_of = [](u32 tick)
	{
		return std::array<u64, 3>{u64{tick} + 1, u64{tick} << 32, ~u64{tick}};
	};
	// The other PC left the scene at `there`, and its report of `tick` came before its inputs.
	const auto run = [&](report kind, u32 there, u32 tick)
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		auto& confirmation = match.peer.confirmation;
		auto& segments = engine.session.segments;
		engine.rows.inputs.resize(here + 64);
		engine.rows.extend(session.playback().match_replay.requested);
		for (u32 at = here - ticks; at < here; ++at)
		{
			engine.rows.claim_match(at) = 1;
			engine.rows.claim_tick(at).combat = state_of(at);
			engine.rows.claim_sample(at).entry_seen = true;
			engine.rows.peer_remote_value.claim(at) = 0;
		}
		engine.next_index = here;
		confirmation.scan_from = here - ticks;
		confirmation.confirmed = confirmation.hash_checked = here - ticks - 1;
		segments.number = segment;
		segments.index = here;
		segments.scene = 9;
		segments.prev_index = 1000;
		segments.peer.slot(segment) = {.number = segment, .index = there, .scene = 9};
		auto call = session.make_boundary();
		if (kind != report::none)
		{
			peer_message::input_message m;
			m.confirmed = static_cast<s32>(tick);
			m.combat = kind == report::equal ? state_of(tick) : std::array<u64, 3>{};
			m.sync.boundary = tick + 1;
			session.queue_message(m, here);
			call.peer().poll(here - 1);
			check(!confirmation.segment_states.compared && !match.peer.fault, "the report did not wait");
		}
		for (u32 at = here - ticks; at < here; ++at)
			engine.rows.peer_remote_arrival.claim(at) = static_cast<s32>(at);
		const auto start = call.segments().peer_segment_ready(segment, here);
		check(start.has_value() == !match.peer.fault);
		call.peer().states().end_segment(here);
		return std::pair{std::string(match.peer.fault ? match.peer.fault : ""), confirmation.session_states};
	};
	for (const u32 there : {here - 2, here, here + 20})
		for (const u32 tick : {here - 4, std::min(here, there) - 1})
		{
			const auto [equal_fault, equal] = run(report::equal, there, tick);
			check(equal_fault.empty() && equal.compared == 1 && equal.missing == ticks - 1, "the report was not compared once");
			const auto [different_fault, different] = run(report::different, there, tick);
			check(different_fault.empty() && different.compared == 1, "a difference on a scene's last frames ended the set");
		}
	const auto [absent_fault, absent] = run(report::none, here, 0);
	check(absent_fault.empty() && absent.compared == 0 && absent.missing == ticks, "a report that never came is counted as missing");
	// This game ran on for two ticks that the other one never ran.
	const auto [alone_fault, alone] = run(report::different, here - 2, here - 1);
	check(alone_fault.empty() && alone.compared == 0, "a tick that only one game ran was compared");
}

// The barrier's own poll reads a report of a tick this PC has confirmed, or of one whose words it still lacks here. The
// scene is over either way.
PBD_TEST(PbdSegmentBarrier, ADifferenceReadAtABarrierIsOnlyLogged)
{
	constexpr u32 segment = 5, here = 1080, first = here - 8, confirmed = here - 5;
	const auto state_of = [](u32 tick)
	{
		return std::array<u64, 3>{u64{tick} + 1, u64{tick} << 32, ~u64{tick}};
	};
	for (const bool waits : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto timeout = session.deadline();
		auto& engine = session.engine();
		auto& match = session.match();
		auto& confirmation = match.peer.confirmation;
		auto& segments = engine.session.segments;
		engine.rows.inputs.resize(here + 64);
		engine.rows.extend(session.playback().match_replay.requested);
		for (u32 at = first; at < here; ++at)
		{
			engine.rows.claim_match(at) = 1;
			engine.rows.claim_tick(at).combat = state_of(at);
			engine.rows.claim_sample(at).entry_seen = true;
			engine.rows.peer_remote_value.claim(at) = 0;
			engine.rows.peer_remote_arrival.claim(at) = static_cast<s32>(at);
		}
		engine.next_index = here;
		confirmation.scan_from = confirmed + 1;
		confirmation.confirmed = confirmed;
		confirmation.hash_checked = first - 1;
		segments.number = segment;
		segments.index = here;
		segments.scene = 2;
		segments.prev_index = here - 100;
		peer_message::input_message m;
		const u32 tick = waits ? confirmed + 2 : confirmed - 1;
		m.confirmed = static_cast<s32>(tick);
		m.combat = {};
		m.sync.boundary = here - 1;
		m.segment = {.number = segment, .first_index = here, .scene = 2, .prev_first_index = here - 100, .prev_scene = 1};
		session.queue_message(m, here);
		auto call = session.make_boundary();
		const auto start = call.segments().wait_peer_segment(segment, here);
		check(!match.peer.fault, match.peer.fault ? match.peer.fault : "");
		check(start && start->boundary == here && engine.active.load(), "a difference of a scene that is over ended the set");
		check(confirmation.differences.empty() && confirmation.segment_states.compared == 1);
		check(confirmation.segment_states.missing == tick - first && confirmation.hash_deferred == (waits ? 1u : 0u));
	}
}

// A start that the other PC cannot have reached would leave the segment before without its closing checks.
PBD_TEST(PbdSegmentBarrier, ASegmentStartsAfterTheOneBefore)
{
	// Both PCs started segment 4 at boundary 1050, where the other one arrived last. Its messages of segment 5 name the start
	// `there`; one of segment 4 comes late and one of segment 5 twice.
	const auto fault_at = [](u32 there) -> std::string
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		auto& segments = engine.session.segments;
		constexpr u32 segment = 5, here = 1080;
		engine.rows.inputs.resize(here + 64);
		engine.rows.extend(session.playback().match_replay.requested);
		engine.next_index = match.peer.confirmation.scan_from = here;
		segments.number = segment;
		segments.index = here;
		segments.scene = 9;
		segments.prev_index = 1000;
		segments.prev_scene = 8;
		const auto announce = [&](const peer_message::segment_fields& entered)
		{
			peer_message::input_message m;
			m.sync.boundary = there;
			m.segment = entered;
			session.queue_message(m, here);
		};
		const peer_message::segment_fields before{.number = segment - 1, .first_index = 1050, .scene = 8, .prev_first_index = 900, .prev_scene = 7};
		const peer_message::segment_fields entered{.number = segment, .first_index = there, .scene = 9, .prev_first_index = 1050, .prev_scene = 8};
		for (const auto& fields : {before, entered, before, entered})
			announce(fields);
		auto call = session.make_boundary();
		call.peer().poll(here - 1);
		const auto start = call.segments().peer_segment_ready(segment, here);
		check(start.has_value() == !match.peer.fault && (!start || *start == std::max(here, there)));
		return match.peer.fault ? match.peer.fault : "";
	};
	// A scene of one tick, a shorter one than here, the same and a longer one.
	for (const u32 there : {1051u, 1070u, 1080u, 1100u})
		check(fault_at(there).empty(), "a start that a game can reach was refused");
	for (const u32 there : {0u, 1000u, 1050u})
		check(fault_at(there) == "session_segment_index_invalid", "the segment started before the one it follows");
}

// The other PC reached this barrier 50 ticks later, ran the scene's one tick and stands at the next barrier. This PC
// reads both of its messages in one poll, or only the later one.
PBD_TEST(PbdSegmentBarrier, ABarrierFollowsAPcThatHasLeftItAgain)
{
	for (const bool first_lost : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto timeout = session.deadline();
		auto& engine = session.engine();
		auto& match = session.match();
		auto& segments = engine.session.segments;
		constexpr u32 segment = 26, here = 16998, there = 17048;
		engine.rows.inputs.resize(there + 64);
		engine.rows.extend(session.playback().match_replay.requested);
		engine.next_index = match.peer.confirmation.scan_from = here;
		match.peer.confirmation.confirmed = match.peer.confirmation.hash_checked = here - 1;
		segments.number = segment;
		segments.index = here;
		segments.scene = 2;
		const auto announce = [&](const peer_message::segment_fields& entered, u32 confirmed)
		{
			peer_message::input_message m;
			m.confirmed = static_cast<s32>(confirmed);
			m.sync.boundary = entered.first_index - 1;
			m.segment = entered;
			for (u32 tick = entered.first_index - 13; tick < entered.first_index + 3; ++tick)
				m.inputs[m.count++] = {tick, 0};
			session.queue_message(m, here);
		};
		if (!first_lost)
			announce({.number = segment, .first_index = there, .scene = 2, .prev_first_index = 16960, .prev_scene = 1}, here - 2);
		announce({.number = segment + 1, .first_index = there + 1, .scene = 3, .prev_first_index = there, .prev_scene = 2}, there - 1);
		auto call = session.make_boundary();
		const auto start = call.segments().wait_peer_segment(segment, here);
		check(!match.peer.fault, match.peer.fault ? match.peer.fault : "");
		check(start && start->boundary == there, "the segment starts where the other PC began it");
		const auto& next = segments.peer.slot(segment + 1);
		check(segments.peer_newest == segment + 1 && next.number == segment + 1 && next.index == there + 1, "its next start is known");
		check(engine.rows.peer_remote_arrival[there + 1] >= 0, "its inputs are kept");
	}
}

// The numbers of a set that ended at this barrier. The loading scene took this PC 38 ticks and the other one 88. Every
// message of that scene had arrived. The next one read came from the scene after: its own inputs or an earlier resend.
PBD_TEST(PbdSegmentBarrier, AShorterLoadingSceneWaitsForTheLongerOne)
{
	for (const u32 first_input : {17034u, 16997u})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto timeout = session.deadline();
		auto& engine = session.engine();
		auto& match = session.match();
		auto& segments = engine.session.segments;
		constexpr u32 segment = 26, loading = 16960, here = 16998, there = 17048, counter = 2186148577;
		engine.rows.inputs.resize(there + 64);
		engine.rows.extend(session.playback().match_replay.requested);
		engine.next_index = here;
		match.peer.prediction.use_arrived = true;
		match.peer.delay.input_delay = 1;
		match.peer.confirmation.scan_from = here - 1;
		match.peer.confirmation.confirmed = here - 2;
		match.peer.confirmation.hash_checked = here - 4;
		for (u32 tick = loading; tick < here; ++tick)
			engine.rows.claim_neutral(tick) = 1;
		segments.number = segment;
		segments.index = here;
		segments.scene = 2;
		segments.counter = counter;
		segments.prev_index = loading;
		segments.prev_scene = 1;
		const auto message = [&](const peer_message::segment_fields& entered, u32 boundary, u32 confirmed, u32 first)
		{
			peer_message::input_message m;
			m.confirmed = static_cast<s32>(confirmed);
			m.sync.boundary = boundary;
			m.segment = entered;
			for (u32 tick = first; tick < first + 16; ++tick)
				m.inputs[m.count++] = {tick, 0};
			session.queue_message(m, here);
		};
		auto call = session.make_boundary();
		// The other PC confirms on through this PC's exit as soon as it hears of it.
		for (u32 boundary = here - 2; boundary < there; ++boundary)
			message({.number = segment - 1, .first_index = loading, .scene = 1}, boundary, boundary < here + 16 ? here - 2 : boundary - 1, boundary - 14);
		call.peer().poll(here - 1);
		check(!match.peer.fault, match.peer.fault ? match.peer.fault : "");
		check(match.peer.confirmation.hash_checked == here - 2 && engine.rows.peer_remote_arrival[here - 1] >= 0 && engine.rows.peer_remote_arrival[there] >= 0,
			"this PC lacks none of the other one's inputs");
		check(!call.segments().peer_segment_ready(segment, here) && !match.peer.fault, "the other PC has not reached the segment");
		message({.number = segment + 1,
					.first_index = there + 1,
					.scene = 3,
					.prev_first_index = there,
					.prev_scene = 2,
					.counter = counter + 51,
					.prev_counter = counter + 50},
			there, there - 1, first_input);
		const auto start = call.segments().wait_peer_segment(segment, here);
		check(!match.peer.fault, match.peer.fault ? match.peer.fault : "");
		check(start && start->boundary == there, "the segment starts where the other PC began it");
		check(segments.peer_newest == segment + 1);
	}
}

// A drop in the connection took the words of all but the first ten ticks of a loading scene, which runs without them.
namespace
{
	constexpr u32 gap_segment = 26, gap_loading = 16900, gap_first = 16910, gap_here = 16998, gap_there = 17048;
	constexpr u32 gap_messages = (gap_here - gap_first + peer_message::max_inputs - 1) / peer_message::max_inputs;

	void open_loading_scene(peer_match_fixture& session)
	{
		auto& engine = session.engine();
		engine.rows.inputs.resize(gap_there + 64);
		engine.rows.extend(session.playback().match_replay.requested);
		for (u32 tick = gap_loading; tick < gap_here; ++tick)
			engine.rows.claim_neutral(tick) = 1;
	}

	// This PC lacks the other one's words and stands at the scene's end.
	void stand_at_the_barrier_with_a_gap(peer_match_fixture& session)
	{
		open_loading_scene(session);
		auto& engine = session.engine();
		auto& peer = session.match().peer;
		auto& segments = engine.session.segments;
		engine.next_index = gap_here;
		peer.prediction.use_arrived = true;
		peer.delay.input_delay = 1;
		peer.confirmation.scan_from = gap_first;
		peer.confirmation.confirmed = peer.confirmation.hash_checked = gap_first - 1;
		segments.number = gap_segment;
		segments.index = gap_here;
		segments.scene = 2;
		segments.prev_index = gap_loading;
		segments.prev_scene = 1;
	}

	// A message of the other PC, which stands at this barrier or, with `left`, at the next one, with its words from `first`.
	void queue_from_the_other_barrier(peer_match_fixture& session, bool left, u32 first, u32 count)
	{
		peer_message::input_message m;
		m.confirmed = static_cast<s32>(left ? gap_there - 1 : gap_here - 2);
		m.sync.boundary = left ? gap_there : gap_there - 1;
		m.segment =
			left ?
				peer_message::segment_fields{
					.number = gap_segment + 1, .first_index = gap_there + 1, .scene = 3, .prev_first_index = gap_there, .prev_scene = 2} :
				peer_message::segment_fields{.number = gap_segment, .first_index = gap_there, .scene = 2, .prev_first_index = gap_loading, .prev_scene = 1};
		for (u32 tick = first; tick < first + count; ++tick)
			m.inputs[m.count++] = {tick, 0};
		session.queue_message(m, gap_here);
	}
} // namespace

// The other PC resends what follows the last tick that this one confirmed, so each message must move that tick on.
PBD_TEST(PbdSegmentBarrier, AResendClosesAGapAtABarrier)
{
	for (const bool left : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		stand_at_the_barrier_with_a_gap(session);
		auto& peer = session.match().peer;
		auto call = session.make_boundary();
		std::optional<u32> start;
		u32 messages = 0;
		for (; !start && messages < 2 * gap_messages; ++messages)
		{
			queue_from_the_other_barrier(session, left, static_cast<u32>(peer.confirmation.confirmed + 1), peer_message::max_inputs);
			call.peer().poll(gap_here - 1);
			start = call.segments().peer_segment_ready(gap_segment, gap_here);
			check(!peer.fault, peer.fault ? peer.fault : "");
		}
		check(start == gap_there, "the gap never closed");
		check(messages == gap_messages, "a message brought words that had arrived");
		check(peer.confirmation.confirmed <= static_cast<s32>(gap_here) - 2, "the row before the barrier was reported");
	}
}

// What the other PC sends before it tells which tick to resend from counts too, though its start is not known yet.
PBD_TEST(PbdSegmentBarrier, AGapClosesBeforeTheOtherPcArrives)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	stand_at_the_barrier_with_a_gap(session);
	auto& peer = session.match().peer;
	auto call = session.make_boundary();
	peer_message::input_message m;
	m.confirmed = gap_here - 2;
	m.sync.boundary = gap_here + 8;
	m.segment = {.number = gap_segment - 1, .first_index = gap_loading, .scene = 1};
	for (u32 tick = gap_first; tick < gap_first + peer_message::max_inputs; ++tick)
		m.inputs[m.count++] = {tick, 0};
	session.queue_message(m, gap_here);
	call.peer().poll(gap_here - 1);
	check(!call.segments().peer_segment_ready(gap_segment, gap_here) && !peer.fault);
	check(peer.confirmation.confirmed == static_cast<s32>(gap_first + peer_message::max_inputs) - 1, "the words that arrived were not confirmed");
}

// The other PC has gone on to the next barrier and is heard first: more messages than one poll takes come before the
// words this PC lacks. The set waits for them.
PBD_TEST(PbdSegmentBarrier, ABarrierOutlastsAGapTheOtherPcHasPassed)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto timeout = session.deadline();
	stand_at_the_barrier_with_a_gap(session);
	auto& match = session.match();
	for (u32 message = 0; message < 300; ++message)
		queue_from_the_other_barrier(session, true, gap_there - 14, peer_message::max_inputs);
	for (u32 first = gap_first; first < gap_here; first += peer_message::max_inputs)
		queue_from_the_other_barrier(session, true, first, peer_message::max_inputs);
	auto call = session.make_boundary();
	const auto start = call.segments().wait_peer_segment(gap_segment, gap_here);
	check(!match.peer.fault, match.peer.fault ? match.peer.fault : "");
	check(start && start->boundary == gap_there, "the segment starts where the other PC began it");
}

// The other PC lacks this one's words. This PC has left the scene and the barrier and stands at the next one, and still
// resends the words of the rows it ran, 16 after each tick that the other PC reports.
PBD_TEST(PbdSegmentBarrier, APcAtTheNextBarrierResendsTheSceneBefore)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	open_loading_scene(session);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	auto& segments = engine.session.segments;
	const auto word_of = [](u32 tick)
	{
		return static_cast<u16>(0x1000 | (tick & 0xff));
	};
	for (u32 tick = gap_loading; tick < gap_here; ++tick)
	{
		auto& row = engine.rows.claim_sample(tick);
		row.entry_seen = true;
		row.raw[peer.role] = word_of(tick);
	}
	engine.rows.claim_sample(gap_there).entry_seen = true;
	engine.next_index = gap_there + 1;
	peer.live.enabled = true;
	peer.delay.input_delay = 1;
	peer.confirmation.scan_from = gap_there;
	peer.confirmation.confirmed = peer.confirmation.hash_checked = gap_there - 1;
	peer.confirmation.remote_confirmed = gap_first - 1;
	segments.number = gap_segment + 1;
	segments.index = gap_there + 1;
	segments.scene = 3;
	auto call = session.make_boundary();
	u32 heard = gap_first; // the first tick the other PC lacks
	u32 rounds = 0;
	for (; heard < gap_here && rounds < 2 * gap_messages; ++rounds)
	{
		// Its report has stood still for longer than the sender waits before it resends.
		peer.confirmation.remote_confirmed_us = session_us() - 300'000;
		for (u32 turn = 0; turn < 2; ++turn)
		{
			peer_message::input_message sent;
			call.peer().append_outgoing_inputs(sent, gap_there);
			for (u32 k = 0; k < sent.count; ++k)
			{
				const auto [tick, word] = sent.inputs[k];
				if (tick != heard || tick >= gap_here)
					continue;
				check(word == word_of(tick), "a resent word is not the one that ran");
				++heard;
			}
		}
		peer_message::input_message report;
		report.confirmed = static_cast<s32>(std::min(heard, gap_here - 1)) - 1;
		report.sync.boundary = gap_there - 1;
		report.segment = {.number = gap_segment, .first_index = gap_there, .scene = 2, .prev_first_index = gap_loading, .prev_scene = 1};
		session.queue_message(report, gap_there);
		call.peer().poll(gap_there);
		check(!peer.fault, peer.fault ? peer.fault : "");
		check(peer.confirmation.remote_confirmed == report.confirmed);
	}
	check(heard == gap_here && rounds == gap_messages, "the other PC never got the words it lacks");
}

namespace
{
	// This PC is ready at the gate of segment 1 and the other one reports progress far ahead, which skips the bounded wait.
	struct held_gate
	{
		u32 hold = fn_hook::gate_hold.load();
		explicit held_gate(session_runtime::rollback_engine& engine, u32 peer_ready)
		{
			auto& gate = engine.session.gate;
			gate.enabled = true;
			gate.seg = engine.session.segments.number = 1;
			gate.lag = 8;
			gate.ready = 1;
			gate.peer_through.slot(1) = {.number = 1, .value = 100000};
			if (peer_ready)
				gate.peer_ready.slot(1) = {.number = 1, .value = peer_ready};
		}
		~held_gate()
		{
			fn_hook::gate_hold.store(hold);
		}
	};
} // namespace

PBD_TEST(PbdSegmentBarrier, AnExitGateHeldForTheOtherPcEndsAfterItsLease)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	held_gate held{engine, 0};
	auto call = session.make_boundary();
	// A PC that never reports a ready index holds the screen, and the hold starts its lease once.
	check(!call.segments().exit_gate(20) && fn_hook::gate_hold.load() == 1 && engine.session.gate.waiting);
	const auto started = engine.session.gate.waiting_from;
	check(!call.segments().exit_gate(21) && engine.session.gate.waiting_from == started && !match.peer.fault);
	check(engine.active.load() && engine.callback.inside() && !engine.session.gate.opened);
	// Past the lease the session ends with the gate still closed.
	engine.session.gate.waiting_from = session_clock::now() - std::chrono::seconds(100);
	check(call.segments().exit_gate(22));
	check(std::string_view(match.peer.fault) == "session_exit_gate_timeout" && !engine.session.gate.opened);
	check(!engine.active.load() && engine.reason.load() == session_runtime::guard_failed && engine.callback.inside());
}

PBD_TEST(PbdSegmentBarrier, AReadyIndexAtTheTopOfItsRangeKeepsTheExitGateClosed)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	// A ready index at the top of its range is not ready: it must not wrap into an open on this PC alone.
	held_gate held{engine, ~u32{0}};
	auto call = session.make_boundary();
	check(!call.segments().exit_gate(20) && fn_hook::gate_hold.load() == 1);
	check(!engine.session.gate.opened && engine.session.gate.waiting && !match.peer.fault && engine.active.load());
}

// The other PC names the index at which it was ready once. A copy of that message, or a later one with another index,
// moves neither a closed gate nor an open one.
PBD_TEST(PbdSegmentBarrier, AnExitGateOpensOnce)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	held_gate held{engine, 0};
	engine.rows.inputs.resize(64);
	engine.rows.extend(session.playback().match_replay.requested);
	auto call = session.make_boundary();
	const auto holds = [&](u32 at, std::initializer_list<u32> ready)
	{
		for (const u32 index : ready)
		{
			peer_message::input_message m;
			m.gate = {.segment = 1, .ready = index + 1, .through = at};
			session.queue_message(m, at);
		}
		check(session.poll(at) && !call.segments().exit_gate(at) && !match.peer.fault);
		return fn_hook::gate_hold.load() == 1;
	};
	check(holds(19, {}), "opened before the other PC was ready");
	check(holds(20, {13, 13}), "opened less than eight boundaries after the later PC");
	check(!holds(21, {13, 40}) && engine.session.gate.opened, "a later index took the first one's place");
	check(!holds(22, {40}));
	engine.session.gate.peer_ready.slot(1).value = 41;
	check(!holds(23, {}), "an open gate was closed again");
}
