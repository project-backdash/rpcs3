#include "pbd_test.h"
#include "peer_auth_fixture.h"

#include "Emu/PBD/core/match/pbd_lobby_set_model.h"
#include "Emu/PBD/core/peer/pbd_peer_auth_state.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/peer/pbd_peer_inputs.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using pbd::test::check;

namespace
{
	namespace auth = pbd::peer_auth;
	namespace message = pbd::peer_message;
	using pbd::test::shared_test_key;
	using bytes = std::vector<std::uint8_t>;
	constexpr std::uint32_t session = 0x1a2b3c4d;
} // namespace

PBD_TEST(PbdPeerRecovery, BindKeepsLoopbackLocalAndRetriesOnlyAPinnedSource)
{
	using namespace pbd::peer_endpoint;
	using address = std::array<std::uint8_t, 16>;
	address global{0x20, 1}, other{0x20, 2}, loop6{};
	loop6.back() = 1;
	const endpoint loop4{family::v4, {127, 0, 0, 1}, 10};
	const endpoint remote{family::v6, other, 10};
	std::vector<endpoint> attempts;
	std::optional<address> chosen = global;
	bool v6 = true;
	unsigned succeed = 1, reports = 0;
	const auto run = [&](endpoint target, std::uint16_t port = 11)
	{
		attempts.clear();
		const auto error = bind_socket(target, port, [&]
			{
				return v6;
			},
			[&]
			{
				return chosen;
			},
			[&](endpoint local)
			{
				attempts.push_back(local);
				return attempts.size() == succeed;
			},
			[&](endpoint local, bool pinned)
			{
				++reports;
				check(local == attempts.back() && pinned == (local.address == global));
			});
		if (!error)
			check(!attempts.empty(), "the socket must be bound before setup can succeed");
		return std::string_view(error ? error : "");
	};
	check(run(loop4).empty() && attempts.front().address == loop4.address);
	check(run({family::v6, loop6, 10}).empty() && attempts.front().address == loop6);
	check(run({family::v4, {192, 168, 1, 7}, 10}).empty() && attempts.front().address == address{});
	// The launcher gave both games the same local endpoint.
	check(run(loop4, 10) == "peer_self_endpoint" && attempts.empty());
	check(run({family::v6, loop6, 10}, 10) == "peer_self_endpoint" && !reports);
	check(run(remote).empty() && attempts.front() == endpoint{family::v6, global, 11} && reports == 1u);
	succeed = 2;
	check(run(remote).empty() && attempts.size() == 2u && attempts.back() == endpoint{family::v6, {}, 11} && reports == 2u);
	// A busy local port cannot be worked around by exposing a loopback session on all interfaces.
	check(run({family::v6, loop6, 10}) == "peer_bind_failed" && attempts.size() == 1u);
	chosen = other;
	succeed = 1;
	check(run(remote, 10) == "peer_self_endpoint" && reports == 2u);
	chosen.reset();
	check(run(remote).empty() && attempts.front().address == address{} && reports == 3u);
	succeed = 2;
	check(run(remote) == "peer_bind_failed" && attempts.size() == 1u && attempts.front().address == address{});
	v6 = false;
	check(run(remote) == "peer_v6only_failed" && attempts.empty() && reports == 3u);
}

PBD_TEST(PbdPeerRecovery, ALongLoadNeedsBothTheOpeningDelayAndSpaceToPublish)
{
	// During a neutral load physical buttons are irrelevant. The delay announcement and the
	// oldest missing confirmation can arrive in separate batches, including the final poll.
	namespace inputs = pbd::peer_inputs;
	for (const bool recovered : {false, true})
	{
		unsigned polls = 0, holds = 0, checks = 0;
		const auto poll = [&]() -> std::optional<inputs::sample>
		{
			check(++polls <= 3u);
			return inputs::sample{polls == 3u && recovered ? 20u : 19u, true, false, false, polls == 1u};
		};
		const auto full = [&](std::uint32_t confirmed)
		{
			++checks;
			return confirmed < 20u;
		};
		const auto hold = [&](bool at_limit)
		{
			check(!at_limit);
			return ++holds == 3u;
		};
		check(inputs::wait(20, true, 0, poll, []
				  {
					  check(false, "a neutral tick waited for buttons");
					  return false;
				  },
				  full, hold) == recovered);
		check(polls == 3u && checks == 2u && holds == (recovered ? 2u : 3u));
	}
}

PBD_TEST(PbdPeerRecovery, ASceneGapTakesOneQuietIntervalAndSixResendWindows)
{
	// After a long load one PC is 50 ticks ahead. Its current packets keep coming, but none
	// contains the 88 inputs the other PC still needs before the VS screen can start.
	namespace inputs = pbd::peer_inputs;
	constexpr std::uint32_t here = 88, there = here + 50;
	std::array<bool, there + 1> arrived{};
	pbd::peer_recovery::input_windows windows;
	constexpr std::uint64_t start = 1'000'000;
	std::uint64_t now = start, progress = start;
	std::uint32_t confirmed = 0, resends = 0;
	const char* fault = nullptr;
	for (unsigned packet = 0; packet < 50; ++packet)
	{
		now += 11'000;
		const auto [first, last] = windows.choose(there, there, static_cast<std::int32_t>(confirmed) - 1, progress, now);
		check(last <= there);
		for (auto tick = first; tick <= last; ++tick)
			arrived[tick] = true;
		const auto usable = [&](std::uint32_t tick)
		{
			return arrived[tick];
		};
		const auto end = inputs::first_unconfirmed(confirmed, here, usable, false, [](std::uint32_t)
			{
				return pbd::throw_break::lookahead_use{};
			},
			usable);
		if (end != confirmed)
		{
			++resends;
			progress = now;
			confirmed = end;
		}
		const auto aligned = inputs::barrier(here, there, confirmed, here, fault);
		check(!fault && aligned.has_value() == (confirmed == here));
		if (aligned)
		{
			check(*aligned == there && resends == 6u);
			// The first interval over 250 ms, then five more turns alternating with current inputs.
			check(now - start == 363'000u);
			return;
		}
	}
	check(false, "missing input was never resent");
}

PBD_TEST(PbdPeerRecovery, ALongerSelectLeadSendsEveryFixedWordBeforeTheReceiverNeedsIt)
{
	for (const std::uint32_t lead : {25u, 30u, 36u})
	{
		pbd::peer_recovery::input_windows windows;
		std::array<std::uint64_t, 160> first_send{};
		for (std::uint32_t tick = 99; tick <= 106; ++tick)
		{
			const auto now = std::uint64_t{tick} * 16'667;
			const auto fixed = tick + (tick == 99 ? 6u : lead);
			const auto [first, last] = windows.choose(tick, fixed, 90, now - 1, now);
			check(last <= fixed && last - first + 1 == message::max_inputs);
			for (auto word = first; word <= last; ++word)
				if (!first_send[word])
					first_send[word] = now;
			if (tick >= 102)
				for (auto word = 99u; word <= fixed; ++word)
					check(first_send[word] && first_send[word] <= std::uint64_t{word} * 16'667);
		}
		check(first_send[106] == 100 * 16'667 && first_send[121] == first_send[106]);
	}
}

PBD_TEST(PbdPeerRecovery, AnOldResendCannotSkipTheFirstNewWordOfALongerLead)
{
	pbd::peer_recovery::input_windows windows;
	constexpr std::uint64_t now = 1'000'000;
	check(windows.choose(99, 99, 60, now, now).second == 99);
	// The first tick of a longer lead falls on the old window's turn. The next boundary has advanced by one.
	check(windows.choose(100, 125, 60, now, now + 250'001).first == 61);
	const auto current = windows.choose(101, 126, 60, now, now + 266'668);
	check(current.first == 100 && current.second == 115);
	// Both peers close the intervening ticks when they agree to start the next scene at 200.
	check(windows.choose(200, 225, 199, now, now + 283'335, 200).first == 200);
}

PBD_TEST(PbdPeerRecovery, DiagnosticsDateOnlyUnambiguousRoundTripsOnTheActiveAuthenticatedPath)
{
	using namespace pbd::peer_recovery;
	const endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const endpoint relay{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 0x2345};
	const context id{"session", "set", 42, 7};
	state link;
	link.configure(id, direct, 1000);
	auto sample = [&](const endpoint& source, std::uint64_t epoch, std::uint64_t echo, std::uint64_t arrival, std::uint64_t unix_ms)
	{
		link.sample_rtt(source, epoch, echo, arrival, unix_ms, 129000);
	};
	sample(direct, 7, 2000, 131000, 90000);
	check(!link.get().sample_unix_ms);
	link.sent(7, 2000);
	link.received(7, 131000, 2000);
	sample(relay, 7, 2000, 131000, 90000);
	sample(direct, 6, 2000, 131000, 90000);
	sample(direct, 7, 1999, 131000, 90000);
	check(!link.get().sample_unix_ms);
	const auto initial = link.get().sequence;
	sample(direct, 7, 2000, 131000, 90000);
	sample(direct, 7, 2000, 130999, 90200);
	const auto doc = pbd::json::json_parser(status_json(link.get(), 989000)).parse();
	check(doc.value && doc.value->find("observedRtt") && doc.value->find("observedRtt")->find("at")->text == "90000" &&
		  doc.value->find("observedRtt")->find("us")->text == "129000" && doc.value->find("setId")->text == "set");
	check(link.get().sequence == initial, "measurement must not change network timing or request a health update");
	check(link.apply({id, 1, operation::stage, 1}, relay, {}, 140000));
	sample(direct, 7, 141000, 280000, 90100);
	check(!link.get().sample_unix_ms);
	check(link.prove(relay, 7, 280000));
	check(link.apply({id, 2, operation::commit, 1}, {}, {}, 280010));
	sample(relay, 7, 290000, 429000, 90300);
	check(!link.get().sample_unix_ms, "an echo sent on two paths is not a single-path measurement");
	const auto after_grace = link.get().previous_until_us + 1;
	sample(relay, 7, after_grace, after_grace + 129000, 152000);
	check(link.get().sample_unix_ms == 152000);
	link.learned(direct, after_grace + 139000);
	sample(direct, 7, after_grace, after_grace + 149000, 153000);
	check(!link.get().sample_unix_ms);
	link.configure({"session", "next-set", 43, 8}, direct, after_grace + 150000);
	sample(direct, 7, after_grace + 151000, after_grace + 281000, 154000);
	check(!link.get().sample_unix_ms, "no carryover across keys");
}

// Before current-key contact, loading silence stays under the start wait's 180 s budget without requesting recovery.
PBD_TEST(PbdPeerRecovery, AnOpponentNotYetHeardUnderTheKeyIsStillLoadingNotALostPath)
{
	using namespace pbd::peer_recovery;
	const endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	state link;
	link.configure({"session", "set", 42, 7}, direct, 1000);
	link.sent(6, 1500);
	link.received(6, 1600);
	constexpr std::uint64_t ready = 2000;
	// The start digest is resent every 10 ms while the other game loads for two minutes.
	for (std::uint64_t elapsed = 0; elapsed <= 120000000; elapsed += 10000)
	{
		link.sent(7, ready + elapsed);
		link.poll(ready + elapsed);
		check(!link.get().recovering && link.get().request_id == 0, "a still-loading opponent was counted as a lost path");
		check(!link.expired(ready + elapsed));
	}
	check(link.get().last_valid_us == 0, "a retired key's input counted as the new key's first contact");
	check(link.timeout(ready, ready + 90000000, session_start, 0) == wait_result::pending, "the start wait was cut at 90 s");
	check(link.timeout(ready, ready + 180000000, session_start, 0) == wait_result::pending);
	check(link.timeout(ready, ready + 180000001, session_start, 0) == wait_result::deadline,
		"an opponent that never arrives must end the start with its own timeout, not as an exhausted recovery");
	// The opponent arrives after 125 s. Its first input neither exhausts the start wait nor arms anything by itself.
	constexpr std::uint64_t heard = ready + 125000000;
	link.received(7, heard);
	link.poll(heard);
	check(!link.get().recovering && link.timeout(ready, heard, session_start, 0) == wait_result::pending,
		"the first contact after a slow load ended the start wait");
	// First contact starts the absolute lease; 500 ms of silence requests recovery.
	check(link.timeout(ready, heard + 89999999, session_start, 0) == wait_result::pending);
	check(link.timeout(ready, heard + 90000000, session_start, 0) == wait_result::recovery_exhausted);
	link.poll(heard + 499999);
	check(!link.get().recovering);
	link.poll(heard + 500000);
	check(link.get().recovering && link.get().request_id == 1, "a heard peer's silence must still ask for recovery");
	// A continuation's fresh key starts unheard again.
	link.configure({"session", "next-set", 42, 8}, direct, heard + 600000);
	link.sent(8, heard + 700000);
	link.poll(heard + 60000000);
	check(!link.get().recovering && link.get().request_id == 0, "a continuation inherited the old key's contact");
}

// The status distinguishes loading from recovery so an unheard peer's receive age cannot imply a restored route.
PBD_TEST(PbdPeerRecovery, TheStartWaitsForALoadingOpponentAndReportsItUnheard)
{
	using namespace pbd::peer_recovery;
	const endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const auto document = [](const state& link, std::uint64_t now)
	{
		auto parsed = pbd::json::json_parser(status_json(link.get(), now)).parse();
		check(parsed.value && parsed.value->find("peerHeard") && parsed.value->find("recovering"));
		return std::move(*parsed.value);
	};
	for (const std::uint64_t contact : {100000ull, 2000000ull})
	{
		state link;
		link.configure({"session", "set", 42, 7}, direct, 1000, 47001);
		constexpr std::uint64_t start = 2000;
		for (std::uint64_t now = start; now < start + contact; now += 10000)
		{
			link.sent(7, now);
			link.poll(now);
			check(!link.traffic().recovering, "the loading opponent was counted as a lost connection");
		}
		const auto waiting = document(link, start + contact - 1);
		check(!waiting.find("peerHeard")->truth && !waiting.find("recovering")->truth, "the status did not say the opponent is unheard");
		link.received(7, start + contact, start);
		link.poll(start + contact);
		const auto heard = document(link, start + contact);
		check(heard.find("peerHeard")->truth && !heard.find("recovering")->truth && heard.find("lastValidReceiveAgoMs")->text == "0");
		link.poll(start + contact + 499999);
		check(!link.traffic().recovering);
		link.poll(start + contact + 600000);
		check(link.traffic().recovering, "a heard opponent's silence must request recovery");
		check(document(link, start + contact + 600000).find("recovering")->truth);
	}
}

PBD_TEST(PbdPeerRecovery, RoundProgressIsFencedWithTheCurrentHealthIdentity)
{
	using namespace pbd::peer_recovery;
	const endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const context identity{"session", "set", 42, 7};
	state link;
	link.configure(identity, direct, 1000);
	const pbd::session_health::progress behind{1, {0, 2}};
	link.observe_progress("session", "set", 42, 7, behind);
	const auto sequence = link.get().sequence;
	check(link.get().progress == behind);
	link.observe_progress("session", "set", 42, 7, behind);
	check(link.get().sequence == sequence, "unchanged scores caused an extra health publication");
	link.observe_progress("old-session", "set", 42, 7, {});
	link.observe_progress("session", "old-set", 42, 7, {});
	link.observe_progress("session", "set", 41, 7, {});
	link.observe_progress("session", "set", 42, 6, {});
	check(link.get().progress == behind && link.get().sequence == sequence, "retired progress changed the current health page");
	link.configure({"session", "next-set", 43, 8}, direct, 2000);
	check(!link.get().progress, "a new set inherited the previous set's round score");
	link.observe_progress("session", "set", 42, 7, behind);
	check(!link.get().progress, "a late old-set observation supplied evidence against the new opponent");
	link.observe_progress("session", "next-set", 43, 8, pbd::session_health::progress{1, {0, 0}});
	check(link.get().progress == pbd::session_health::progress{1, {0, 0}});
	const auto changed = link.get().sequence;
	link.observe_progress("session", "next-set", 43, 8, pbd::session_health::progress{1, {5, 0}});
	check(!link.get().progress && link.get().sequence == changed + 1, "invalid progress did not invalidate the current observation");
	link.observe_progress("session", "next-set", 43, 8, {});
	check(!link.get().progress && link.get().sequence == changed + 1, "repeated unknown progress caused an extra health publication");
}

PBD_TEST(PbdPeerRecovery, OutagesRetainTheSameContextAndPauseBothWaitBudgets)
{
	using namespace pbd::peer_recovery;
	const pbd::peer_endpoint::endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	for (const std::uint64_t seconds : {1ull, 5ull, 15ull, 30ull, 60ull})
	{
		state link;
		link.configure({"session", "set", 42, 7}, direct, 1000);
		link.received(7, 1000);
		const auto credit = link.paused(1000);
		link.poll(501000);
		check(link.get().recovering && link.get().request_id == 1);
		const auto resumed = 1000 + seconds * 1000000 + 250000;
		link.poll(resumed);
		check(!link.expired(resumed));
		// The first valid datagram needs transit time after the full sixty-second outage.
		link.received(7, resumed);
		check(!link.get().recovering && link.get().identity.epoch == 7 && link.get().identity.peer_session == 42);
		check(link.wait_elapsed(1000, resumed, credit) == 500000);
		check(link.wait_elapsed(1000, resumed, credit) < 60000000);
		check(link.timeout(1000, resumed, input_hold, credit) == wait_result::pending);
	}
}

PBD_TEST(PbdPeerRecovery, ReconnectUiOnlyRefreshesAtAQuiescentFrameHandshake)
{
	using pbd::peer_recovery::refresh_at_handshake;
	check(refresh_at_handshake(true, false, true, true));
	check(!refresh_at_handshake(false, false, true, true));
	check(!refresh_at_handshake(true, true, true, true));
	check(!refresh_at_handshake(true, false, false, true));
	check(!refresh_at_handshake(true, false, true, false));
}

PBD_TEST(PbdPeerRecovery, StageRequiresCurrentPeerProofBeforeCommit)
{
	using namespace pbd::peer_recovery;
	const pbd::peer_endpoint::endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const pbd::peer_endpoint::endpoint relay{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 0x2345};
	const context identity{"session", "set", 42, 7};
	state link;
	link.configure(identity, direct, 1000);
	command stage{identity, 1, operation::stage, 1};
	check(link.apply(stage, relay) && link.get().active == direct && link.probe(7) == relay);
	command commit{identity, 2, operation::commit, 1};
	check(!link.apply(commit) && std::string_view(link.get().reason) == "candidate_unverified" && link.get().active == direct);
	check(!link.prove(relay, 6) && !link.prove(direct, 7));
	check(link.prove(relay, 7) && link.get().verified_proposal == 1 && link.get().active == direct);
	commit.serial = 3;
	check(link.apply(commit) && link.get().active == relay && link.get().active_proposal == 1 && !link.probe(7));
	check(!link.apply(commit) && link.get().command_serial == 3);
	stage.serial = stage.proposal = 4;
	stage.identity.epoch = 6;
	check(!link.apply(stage, direct) && std::string_view(link.get().reason) == "stale_context" && link.get().active == relay);
}

PBD_TEST(PbdPeerRecovery, ANewEpochCancelsOldProbesAndProofs)
{
	using namespace pbd::peer_recovery;
	const pbd::peer_endpoint::endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const pbd::peer_endpoint::endpoint relay{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 0x2345};
	state link;
	context identity{"session", "set", 42, 7};
	link.configure(identity, direct, 1000);
	link.received(7, 1000);
	check(link.apply({identity, 1, operation::stage, 1}, relay) && link.prove(relay, 7));
	identity.epoch = 8;
	identity.set_id = "next-set";
	link.configure(identity, direct, 2000);
	check(!link.probe(7) && !link.probe(8) && link.get().verified_proposal == 0 && link.get().command_serial == 1);
	link.poll(90502000);
	check(!link.get().recovering && link.get().request_id == 0 && !link.expired(90502000),
		"a fresh key must finish its own handshake before silence can request path recovery");
	link.received(7, 90502000);
	link.poll(90502001);
	check(!link.get().recovering && link.get().last_valid_us == 0, "a retired key cannot establish the new path");
	check(!link.prove(relay, 7));
	check(!link.apply({identity, 2, operation::commit, 1}) && link.get().active == direct);
	check(link.apply({identity, 3, operation::stage, 3}, relay));
	check(link.apply({identity, 4, operation::cancel, 3}) && !link.probe(8) && link.get().active == direct);
	link.received(8, 90503000);
	link.poll(91003000);
	check(link.get().recovering && link.get().request_id == 1, "the new key's first input must enable normal loss detection");
}

PBD_TEST(PbdPeerRecovery, ReconfiguringTheSameContextPreservesLossDetection)
{
	using namespace pbd::peer_recovery;
	const pbd::peer_endpoint::endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const context identity{"session", "set", 42, 7};
	state link;
	link.configure(identity, direct, 1000, 47001);
	link.received(7, 1000);
	link.configure(identity, direct, 2000, 47002, 48002);
	check(link.get().relay_local_port == 48002);
	link.poll(501000);
	check(link.get().recovering && link.get().request_id == 1 && link.get().local_port == 47002,
		"an unchanged context refresh must not forget established traffic or restart its loss timer");
	link.configure(identity, direct, 90000000, 47002);
	check(link.expired(90501000), "repeating one configuration must not extend its recovery lease");
}

PBD_TEST(PbdPeerRecovery, PathDocumentsAreBoundedAndDoNotCarryKeys)
{
	using namespace pbd::peer_recovery;
	const std::string text =
		R"({"schema":"pbd-network-path-1","sessionId":"session","setId":"set","peerSession":42,"keyEpoch":7,"serial":1,"operation":"stage","proposalSerial":1,"address":"127.0.0.1","port":47003})";
	const auto parsed = parse(text, 1);
	check(parsed.value && parsed.value->address == "127.0.0.1" && parsed.value->port == 47003);
	check(!parse(text, 2).value);
	check(!parse(text.substr(0, text.size() - 1) + R"(,"key":"never accepted"})", 1).value);
	check(!parse(std::string(4097, ' '), 1).value);
	state link;
	link.configure({"session", "set", 42, 7}, {pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234}, 1000);
	link.received(7, 1000);
	link.poll(501000);
	check(link.expired(90501000));
	check(link.timeout(1000, 90501000, input_hold, 0) == wait_result::recovery_exhausted);
	const auto document = pbd::json::json_parser(status_json(link.get(), 501000)).parse();
	check(document.value && document.value->find("recovering")->truth && document.value->find("keyEpoch")->text == "7");
}

PBD_TEST(PbdPeerRecovery, AProofMustFollowStagingAndStayFreshUntilTheTargetChanges)
{
	using namespace pbd::peer_recovery;
	const pbd::peer_endpoint::endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const pbd::peer_endpoint::endpoint relay{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 0x2345};
	const context identity{"session", "set", 42, 7};
	state link;
	link.configure(identity, direct, 1000, 47001);
	check(link.apply({identity, 1, operation::stage, 1}, relay, {}, 2000));
	check(!link.prove(relay, 7, 1999));
	check(link.prove(relay, 7, 3000));
	check(!link.apply({identity, 2, operation::commit, 1}, {}, {}, 1003001));
	check(std::string_view(link.get().reason) == "candidate_stale" && link.get().active == direct);
	check(link.prove(relay, 7, 1004000));
	bool target_changed = false;
	check(link.apply({identity, 3, operation::commit, 1}, {}, [&](const auto& target)
		{
			check(target == relay);
			target_changed = true;
		},
		1005000));
	check(target_changed && link.get().active_proposal == 1);
	const auto status = pbd::json::json_parser(status_json(link.get(), 1005000)).parse();
	check(status.value->find("family")->text == "4" && status.value->find("localPort")->text == "47001");
}

PBD_TEST(PbdPeerRecovery, OneSidedCommitKeepsTheOldPathForSixtySecondsWithoutChangingKeys)
{
	using namespace pbd::peer_recovery;
	const pbd::peer_endpoint::endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const pbd::peer_endpoint::endpoint relay{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 0x2345};
	context identity{"session", "set", 42, 7};
	state link;
	link.configure(identity, direct, 1000);
	check(link.apply({identity, 1, operation::stage, 1}, relay, {}, 2000) && link.prove(relay, 7, 3000));
	check(link.apply({identity, 2, operation::commit, 1}, {}, {}, 4000));
	check(link.previous(7, 60003999) == direct && link.allows(direct, 7, 60003999));
	check(!link.previous(7, 60004001) && !link.allows(direct, 7, 60004001));
	check(!link.previous(8, 5000) && !link.allows(direct, 8, 5000));
	check(link.get().active == relay && link.get().identity == identity);
	identity.epoch = 8;
	identity.set_id = "next-set";
	link.configure(identity, relay, 5000);
	check(!link.previous(7, 5001) && !link.previous(8, 5001) && !link.allows(direct, 8, 5001));
}

PBD_TEST(PbdPeerRecovery, RealAuthenticatedInputsResumeAfterSixtySecondsAndProveBothRoutes)
{
	using namespace pbd::peer_recovery;
	const pbd::peer_endpoint::endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const pbd::peer_endpoint::endpoint relay{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 0x2345};
	auth::state sender, receiver;
	check(sender.install(shared_test_key(), 0) && receiver.install(shared_test_key(), 1));
	const context identity{"session", "set", session, receiver.epoch()};
	state link;
	link.configure(identity, direct, 1000, 47002);
	message::input_message input;
	input.role = 0;
	input.confirmed = 99;
	input.combat = {11, 22, 33};
	input.sync.session = session;
	input.sync.boundary = 100;
	input.segment.number = 1;
	input.segment.scene = 17;
	input.count = 1;
	input.inputs[0] = {100, 0x1234};
	std::array<std::uint8_t, message::max_input_bytes> payload{};
	const auto payload_size = message::encode_input(input, payload);
	check(payload_size);
	const auto packet = [&]
	{
		bytes result(auth::maximum_bytes);
		result.resize(sender.send(std::span(payload).first(payload_size), result));
		return result;
	};
	const auto accept = [&](const bytes& wire, const pbd::peer_endpoint::endpoint& from, std::uint64_t now)
	{
		const auto received = receiver.receive(wire);
		check(received);
		message::input_message decoded;
		check(message::read_session_input(received->payload, 1, session, {0, 1000, 100, 16, 1}, decoded) == message::input_check::valid);
		check(decoded.confirmed == 99 && decoded.combat == input.combat && decoded.inputs[0].tick == 100 && decoded.inputs[0].value == 0x1234);
		check(from == direct || link.allows(from, received->epoch, now));
		link.received(received->epoch, now);
		if (link.allows(from, received->epoch, now))
			check(link.prove(from, received->epoch, now));
	};
	accept(packet(), direct, 1000);
	const auto credit = link.paused(1000);
	link.poll(501000);
	for (std::uint64_t elapsed = 1000000; elapsed <= 60000000; elapsed += 1000000)
	{
		packet(); // The direct path drops complete authenticated datagrams; no neutral input or replacement key is invented.
		link.poll(1000 + elapsed);
		check(link.traffic().recovering && !link.expired(1000 + elapsed));
	}
	check(link.apply({identity, 1, operation::stage, 1}, relay, {}, 60002000));
	accept(packet(), direct, 60003000); // A faster old-route packet must not consume the candidate's distinct sequence.
	const auto candidate_packet = packet();
	accept(candidate_packet, relay, 60004000);
	check(!receiver.receive(candidate_packet));
	check(link.get().verified_proposal == 1 && link.get().active == direct);
	check(link.apply({identity, 2, operation::commit, 1}, {}, {}, 60005000));
	check(link.get().active == relay && link.get().identity == identity && receiver.epoch() == identity.epoch);
	check(link.timeout(1000, 60005000, input_hold, credit) == wait_result::pending);
	auto corrupt = packet();
	corrupt.back() ^= 1;
	check(!receiver.receive(corrupt));
}

PBD_TEST(PbdPeerRecovery, EachSceneBarrierHasTwoMinutesFromItsOwnEntry)
{
	using namespace pbd::peer_recovery;
	constexpr std::uint64_t start = 2'000'000;
	constexpr std::uint64_t budget = 120'000'000;
	state links[2];
	for (auto& link : links)
	{
		link.configure({"session", "set", session, 7}, {}, 1000);
		link.sent(7, 1000);
		link.received(7, 1000, 1000);
	}
	// One PC waits while the other loads for 110 s. Both still exchange valid inputs, even if neither
	// can advance any further. The second PC can itself have to wait for missing words at the barrier.
	constexpr auto late = start + 110'000'000;
	for (auto now = start; now <= late + budget; now += 250'000)
	{
		for (unsigned side = 0; side < 2; ++side)
		{
			auto& link = links[side];
			link.received(7, now, now);
			link.poll(now);
			check(!link.traffic().recovering);
			const auto from = side ? late : start;
			if (now < from)
				continue;
			const auto result = link.timeout(from, now, scene_barrier, 0);
			if (now - from < budget)
				check(result == wait_result::pending, "a slow load was counted as a lost connection");
			else
				check(result == wait_result::deadline, "keepalives renewed the barrier");
		}
	}
}

PBD_TEST(PbdPeerRecovery, APeerNeverHeardKeepsEachWaitLimit)
{
	using namespace pbd::peer_recovery;
	constexpr std::uint64_t start = 1000;
	state link;
	link.configure({"session", "set", session, 7}, {}, start);
	link.sent(7, start);
	check(link.timeout(start, start + 60'000'000, exit_gate, 0) == wait_result::pending);
	check(link.timeout(start, start + 60'000'001, exit_gate, 0) == wait_result::deadline);
	check(link.timeout(start, start + 60'000'001, exit_gate, 0, true) == wait_result::deadline,
		"the receiver's last watch cannot prove contact under a fresh recovery key");
	check(link.timeout(start, start + 120'000'000, scene_barrier, 0) == wait_result::pending);
	check(link.timeout(start, start + 120'000'001, scene_barrier, 0) == wait_result::deadline);
	check(link.timeout(start, start + 300'000'000, opening_input, 0) == wait_result::pending);
	check(link.timeout(start, start + 300'000'001, opening_input, 0) == wait_result::deadline);
}

PBD_TEST(PbdPeerRecovery, LateContactAndRecoveredTimeDoNotMoveTheSceneDeadline)
{
	using namespace pbd::peer_recovery;
	constexpr std::uint64_t start = 1000, budget = 120'000'000;
	state link;
	link.configure({"session", "set", session, 7}, {}, start);
	link.sent(7, start);
	constexpr auto heard = start + 80'000'000;
	link.received(7, heard, start);
	link.poll(heard + 500'000);
	check(link.traffic().recovering);
	link.received(7, heard + 20'000'000, heard);
	check(!link.traffic().recovering && link.paused(heard + 20'000'000) > 0);
	check(link.timeout(start, start + budget - 1, scene_barrier, 0) == wait_result::pending);
	check(link.timeout(start, start + budget, scene_barrier, 0) == wait_result::deadline);
}

PBD_TEST(PbdPeerRecovery, BothSidesKeepInputAndExitWaitsThroughAOneWaySixtySecondOutage)
{
	using namespace pbd::peer_recovery;
	state legacy;
	check(legacy.timeout(1000, 60001000, input_hold, 0) == wait_result::pending);
	check(legacy.timeout(1000, 60002000, input_hold, 0) == wait_result::deadline);
	for (unsigned lost_sender = 0; lost_sender < 2; ++lost_sender)
	{
		auth::state peers[2];
		state links[2];
		std::uint64_t credit[2]{};
		for (unsigned side = 0; side < 2; ++side)
		{
			check(peers[side].install(shared_test_key(), side));
			links[side].configure({"session", "set", session, peers[side].epoch()},
				{pbd::peer_endpoint::family::v4, {10, 0, 0, static_cast<std::uint8_t>(2 - side)}, 0x1234}, 1000);
			links[side].received(peers[side].epoch(), 1000);
			credit[side] = links[side].paused(1000);
		}
		const auto transmit = [&](unsigned side, std::uint64_t now, bool dropped)
		{
			message::input_message input;
			input.role = side;
			input.confirmed = 99;
			input.combat = {11, 22, 33};
			input.sync.session = session;
			input.sync.send_us = now;
			input.sync.boundary = 100;
			input.segment.number = 1;
			input.segment.scene = 17;
			input.gate = {1, 101, 100};
			input.count = 1;
			input.inputs[0] = {100, static_cast<std::uint16_t>(0x1234 + side)};
			std::array<std::uint8_t, message::max_input_bytes> payload{};
			const auto size = message::encode_input(input, payload);
			bytes wire(auth::maximum_bytes);
			wire.resize(peers[side].send(std::span(payload).first(size), wire));
			check(!wire.empty());
			if (dropped)
				return;
			const auto received = peers[1 - side].receive(wire);
			check(received);
			message::input_message decoded;
			check(message::read_session_input(received->payload, 1 - side, session, {0, 1000, 100, 16, 1}, decoded) == message::input_check::valid);
			check(decoded.combat == input.combat && decoded.inputs[0].value == input.inputs[0].value);
			check(decoded.sync.boundary == 100 && decoded.gate.segment == 1 && decoded.gate.ready == 101 && decoded.gate.through == 100);
			links[1 - side].received(received->epoch, now);
		};
		pbd::session_wait::leave_read leave_reads[2];
		constexpr std::uint64_t resumed = 60251000; // Full60s blackout plus250ms transit after the original1000us timestamp.
		for (std::uint64_t now = 1000; now <= resumed; now += 250000)
		{
			for (unsigned side = 0; side < 2; ++side)
				transmit(side, now, side == lost_sender && now < resumed);
			for (unsigned side = 0; side < 2; ++side)
			{
				links[side].poll(now);
				// The input hold and both loading waits must survive this outage on either PC.
				check(links[side].timeout(1000, now, input_hold, credit[side]) == wait_result::pending);
				check(links[side].timeout(1000, now, exit_gate, credit[side]) == wait_result::pending);
				check(links[side].timeout(1000, now, scene_barrier, credit[side]) == wait_result::pending);
				const auto pad = (now - 1000) % 500000 ? pbd::session_wait::leave_button : std::uint16_t{0};
				auto& read = leave_reads[side];
				read = pbd::session_wait::read_leave(std::chrono::milliseconds((now - 1000) / 1000),
					pbd::session_wait::leave_kind::set, pad, read);
				check(!read.chosen, "a Circle attack aborted same-game input/exit recovery");
			}
		}
		for (unsigned side = 0; side < 2; ++side)
		{
			check(links[side].matches("session", "set", session, peers[side].epoch()));
			check(!links[side].traffic().recovering);
			credit[side] = links[side].paused(resumed);
		}
		// A fresh input hold gets its own lease. At a scene barrier the silent direction instead has
		// 90 s from the start of recovery, and the PC still hearing frozen inputs has 120 s in all.
		for (std::uint64_t elapsed = 0; elapsed <= 120000000; elapsed += 250000)
		{
			const auto now = resumed + elapsed;
			for (unsigned side = 0; side < 2; ++side)
				transmit(side, now, side == lost_sender);
			for (unsigned side = 0; side < 2; ++side)
			{
				links[side].poll(now);
				const auto expected = elapsed < 90000000 ? wait_result::pending : wait_result::recovery_exhausted;
				check(links[side].timeout(resumed, now, input_hold, credit[side]) == expected);
				const auto barrier = links[side].timeout(resumed, now, scene_barrier, credit[side]);
				check(links[side].timeout(resumed, now, exit_gate, credit[side]) == barrier);
				if (side != lost_sender && elapsed >= 90500000)
					check(barrier == wait_result::recovery_exhausted);
				else
					check(barrier == (elapsed < 120000000 ? wait_result::pending : wait_result::deadline));
			}
		}
	}
}

PBD_TEST(PbdPeerRecovery, ASecondHandoverProofSurvives250MillisecondsAlongsideFastActiveTraffic)
{
	using namespace pbd::peer_recovery;
	const pbd::peer_endpoint::endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const pbd::peer_endpoint::endpoint active{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 0x2345};
	const pbd::peer_endpoint::endpoint candidate{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 0x3456};
	auth::state sender, receiver;
	check(sender.install(shared_test_key(), 0) && receiver.install(shared_test_key(), 1));
	const context identity{"session", "set", session, receiver.epoch()};
	state link;
	link.configure(identity, direct, 1000);
	check(link.apply({identity, 1, operation::stage, 1}, active, {}, 1000) && link.prove(active, identity.epoch, 1000));
	check(link.apply({identity, 2, operation::commit, 1}, {}, {}, 1000));
	check(link.apply({identity, 3, operation::stage, 3}, candidate, {}, 1000));
	message::input_message input;
	input.role = 0;
	input.sync.session = session;
	input.sync.boundary = 100;
	input.segment.number = 1;
	input.segment.scene = 17;
	input.count = 1;
	input.inputs[0] = {100, 0x1234};
	std::array<std::uint8_t, message::max_input_bytes> payload{};
	const auto size = message::encode_input(input, payload);
	std::uint64_t sent = 0;
	const auto packet = [&]
	{
		bytes wire(auth::maximum_bytes);
		wire.resize(sender.send(std::span(payload).first(size), wire));
		check(!wire.empty());
		++sent;
		return wire;
	};
	const auto accept = [&](const bytes& wire, endpoint from, std::uint64_t now)
	{
		const auto received = receiver.receive(wire);
		check(received, "fast active traffic must not age the slower candidate out of authentication");
		check(from == active || link.allows(from, received->epoch, now));
		message::input_message decoded;
		check(message::read_session_input(received->payload, 1, session, {0, 1000, 100, 16, 1}, decoded) == message::input_check::valid);
		check(decoded.inputs[0].value == 0x1234);
		if (from == candidate)
			check(link.prove(from, received->epoch, now));
	};
	struct delayed
	{
		unsigned step;
		endpoint from;
		bytes wire;
	};
	std::vector<delayed> pending;
	unsigned candidate_packets = 0, previous_packets = 0;
	input_windows windows;
	for (unsigned step = 0; step < 125; ++step)
	{
		const auto now = 1000 + std::uint64_t{step} * 10000;
		if (step < 100)
		{
			accept(packet(), active, now); // The active path stays fast during make-before-break.
			const auto target = windows.resend_target(link.probe(identity.epoch), link.previous(identity.epoch, now));
			check(target);
			pending.push_back({step + 25, *target, packet()}); // 100Hz held retransmits, 250ms extra latency.
			candidate_packets += *target == candidate;
			previous_packets += *target == direct;
		}
		if (!pending.empty() && pending.front().step == step)
		{
			accept(pending.front().wire, pending.front().from, now);
			pending.erase(pending.begin());
		}
	}
	check(pending.empty() && sent == 200 && candidate_packets == 50 && previous_packets == 50);
	check(link.get().verified_proposal == 3 && link.get().active == active);
	check(link.apply({identity, 4, operation::commit, 3}, {}, {}, 1251000));
	check(link.get().active == candidate && receiver.epoch() == identity.epoch);
}

PBD_TEST(PbdPeerRecovery, BothWindowsReachEveryRouteDuringAStalledConfirmation)
{
	using namespace pbd::peer_recovery;
	const endpoint previous{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 1001};
	const endpoint candidate{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 1002};
	constexpr std::uint64_t progress = 1000;
	for (const bool warm : {false, true})
	{
		input_windows windows;
		if (warm)
		{
			windows.choose(17048, 17049, 16909, progress, progress + 250'000);
			check(windows.resend_target(candidate, previous) == candidate);
		}
		std::array<unsigned, 3> older{}, current{};
		for (unsigned step = 0; step < 4; ++step)
		{
			const auto now = progress + 250'001 + step * 10'000;
			const auto [first, last] = windows.choose(17048, 17049, 16909, progress, now);
			check(last == first + message::max_inputs - 1 && (first == 16910 || last == 17049));
			auto& paths = first == 16910 ? older : current;
			++paths[0];
			const auto extra = windows.resend_target(candidate, previous);
			check(extra == candidate || extra == previous);
			++paths[extra == candidate ? 1 : 2];
		}
		check(older == current && older == std::array<unsigned, 3>{2, 1, 1});
		check(windows.resend_target({}, previous) == previous);
		check(windows.resend_target(candidate, {}) == candidate);
		check(!windows.resend_target({}, {}));
	}
}

PBD_TEST(PbdPeerRecovery, ThreeHoursOfAuthenticatedTrafficSurvivesAsymmetricLossAndJitter)
{
	using namespace pbd::peer_recovery;
	struct delayed_packet
	{
		std::uint64_t arrival;
		unsigned receiver;
		bytes wire;
	};
	for (const unsigned loss : {5u, 20u, 50u})
	{
		auth::state peers[2];
		state links[2];
		std::uint64_t accepted[2]{};
		for (unsigned side = 0; side < 2; ++side)
		{
			check(peers[side].install(shared_test_key(), side));
			links[side].configure({"session", "set", session, peers[side].epoch()},
				{pbd::peer_endpoint::family::v4, {10, 0, 0, static_cast<std::uint8_t>(2 - side)}, 0x1234}, 1000);
		}
		std::vector<delayed_packet> pending;
		// Virtual time exercises the real MAC, replay window and input decoder, without a wall-clock three-hour test.
		// The frozen boundary/input/hash tuple is the same one retransmitted while a game is held.
		for (std::uint64_t step = 0; step <= 108004; ++step)
		{
			const auto elapsed = step * 100000, now = 1000 + elapsed;
			if (step <= 108000)
				for (unsigned side = 0; side < 2; ++side)
				{
					message::input_message input;
					input.role = side;
					input.confirmed = 99;
					input.combat = {11, 22, 33};
					input.sync.session = session;
					input.sync.send_us = now;
					input.sync.boundary = 100;
					input.segment.number = 1;
					input.segment.scene = 17;
					input.count = 1;
					input.inputs[0] = {100, static_cast<std::uint16_t>(0x1234 + side)};
					std::array<std::uint8_t, message::max_input_bytes> payload{};
					const auto size = message::encode_input(input, payload);
					bytes wire(auth::maximum_bytes);
					wire.resize(peers[side].send(std::span(payload).first(size), wire));
					check(!wire.empty() && auth::detail::load<std::uint64_t>(wire, 12) == step + 1);
					const bool blackout = side == 0 ? elapsed >= 1800000000 && elapsed < 1860000000 :
					                                  elapsed >= 3600000000 && elapsed < 3660000000;
					const unsigned direction_loss = side == 0 ? loss : 5;
					if (!blackout && (step * 37 + side * 17) % 100 >= direction_loss)
						pending.push_back({now + 100000 + (step * 7919 + side * 8347) % 150001, 1 - side, std::move(wire)});
				}
			for (auto& link : links)
				link.poll(now);
			for (std::size_t index = 0; index < pending.size();)
			{
				if (pending[index].arrival > now)
				{
					++index;
					continue;
				}
				const auto side = pending[index].receiver;
				const auto received = peers[side].receive(pending[index].wire);
				check(received);
				message::input_message decoded;
				check(message::read_session_input(received->payload, side, session, {0, 1000, 100, 16, 1}, decoded) == message::input_check::valid);
				check(decoded.confirmed == 99 && decoded.combat == std::array<std::uint64_t, 3>{11, 22, 33});
				check(decoded.inputs[0].tick == 100 && decoded.inputs[0].value == 0x1234 + (1 - side));
				links[side].received(received->epoch, now);
				++accepted[side];
				pending[index] = std::move(pending.back());
				pending.pop_back();
			}
			check(!links[0].expired(now) && !links[1].expired(now));
		}
		check(pending.empty());
		for (unsigned side = 0; side < 2; ++side)
		{
			check(accepted[side] > 40000 && links[side].get().request_id >= 1);
			check(!links[side].traffic().recovering && links[side].paused(10800401000) >= 59000000);
			check(links[side].matches("session", "set", session, peers[side].epoch()));
		}
	}
}

// A failed send direction is detected through current-key echoes; a peer receiving nothing needs launcher coordination.
// Both cases recover through the same stage/proof/commit sequence, including fresh continuation keys.
PBD_TEST(PbdPeerRecovery, FirstInputLossRecoversBothDirectionsAndFreshContinuationKeys)
{
	using namespace pbd::peer_recovery;
	const endpoint direct{pbd::peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const endpoint relay{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 0x2345};
	const auto document = [](const state& link, std::uint64_t now)
	{
		auto parsed = pbd::json::json_parser(status_json(link.get(), now)).parse();
		check(parsed.value && parsed.value->find("sent") && parsed.value->find("sentAgoMs") && parsed.value->find("peerHeard"),
			"the status does not say whether this game is sending under the key");
		return std::move(*parsed.value);
	};
	for (const bool continuation : {false, true})
		for (unsigned delivery = 0; delivery < 3; ++delivery)
		{
			std::array<auth::state, 2> peers;
			std::array<state, 2> links;
			std::array<context, 2> identities;
			// The newest send time each side has received from the other, which its own inputs echo. A continuation's
			// previous key leaves its last old-key echo in place.
			std::array<std::uint64_t, 2> newest{};
			for (unsigned side = 0; side < 2; ++side)
			{
				check(peers[side].install(shared_test_key(), side));
				links[side].configure({"session", "old-set", session, peers[side].epoch()}, direct, 1000);
				if (continuation)
				{
					links[side].sent(peers[side].epoch(), 900);
					links[side].received(peers[side].epoch(), 1000, 900);
					newest[side] = 950;
					auto next_key = shared_test_key();
					next_key[0] ^= 1;
					check(peers[side].install(next_key, side));
				}
				identities[side] = {"session", "set", session, peers[side].epoch()};
				links[side].configure(identities[side], direct, 2000);
				links[side].poll(60000000);
				check(!links[side].get().recovering, "healthy boot/key staging was counted as an active path fault");
				const auto booted = document(links[side], 60000000);
				check(!booted.find("sent")->truth && booted.find("sentAgoMs")->text == "0",
					"a game that has sent nothing under the key was reported as sending");
			}
			const auto send = [&](unsigned side, std::uint64_t now, bool deliver, bool via_relay)
			{
				message::input_message input;
				input.role = side;
				input.confirmed = 99;
				input.combat = {11, 22, 33};
				input.sync.session = session;
				input.sync.send_us = now;
				input.sync.echo_us = newest[side];
				input.sync.boundary = 100;
				input.segment.number = 1;
				input.segment.scene = 17;
				input.count = 1;
				input.inputs[0] = {100, static_cast<std::uint16_t>(0x1234 + side)};
				std::array<std::uint8_t, message::max_input_bytes> raw{};
				const auto size = message::encode_input(input, raw);
				check(size);
				bytes wire(auth::maximum_bytes);
				wire.resize(peers[side].send(std::span(raw).first(size), wire));
				check(!wire.empty());
				links[side].sent(peers[side].epoch(), now);
				if (!deliver)
					return;
				const auto other = 1 - side;
				const auto packet = peers[other].receive(wire);
				check(packet);
				message::input_message decoded;
				check(message::read_session_input(packet->payload, other, session, {0, 1000, 100, 16, 1}, decoded) == message::input_check::valid);
				check(decoded.count == 1 && decoded.inputs[0].tick == 100 && decoded.inputs[0].value == 0x1234 + side && decoded.combat == input.combat);
				check(message::input_echo_us(packet->payload) == decoded.sync.echo_us && decoded.sync.echo_us == newest[side]);
				if (via_relay)
					check(links[other].allows(relay, packet->epoch, now) && links[other].prove(relay, packet->epoch, now));
				newest[other] = decoded.sync.send_us;
				links[other].received(packet->epoch, now, message::input_echo_us(packet->payload));
			};
			constexpr std::uint64_t activated = 60001000;
			for (std::uint64_t elapsed = 0; elapsed <= 60000000; elapsed += 250000)
			{
				for (unsigned side = 0; side < 2; ++side)
					send(side, activated + elapsed, delivery == side + 1, false);
				for (auto& link : links)
				{
					link.poll(activated + elapsed);
					check(link.timeout(activated, activated + elapsed, session_start, 0) == wait_result::pending);
				}
			}
			if (delivery)
			{
				// delivery 1: side 0's inputs reach side 1, side 1's are lost.
				const unsigned hears = delivery == 1 ? 1 : 0;
				check(links[hears].get().recovering && links[hears].get().request_id == 1,
					"the side whose sends never arrive did not ask for recovery");
				check(!links[1 - hears].get().recovering && links[1 - hears].get().request_id == 0,
					"a side that never heard the peer counted it as a lost path");
			}
			else
				for (const auto& link : links)
				{
					check(!link.get().recovering && link.get().request_id == 0, "an unheard peer is indistinguishable from one still loading");
					// Both games have sent for a minute and heard nothing: what the launcher stages the relay from.
					const auto waiting = document(link, activated + 60000000);
					check(waiting.find("sent")->truth && !waiting.find("peerHeard")->truth && waiting.find("sentAgoMs")->text == "60000",
						"the status did not say how long this game has sent unheard");
				}
			constexpr auto restored = activated + 60250000;
			for (unsigned side = 0; side < 2; ++side)
				check(links[side].apply({identities[side], 1, operation::stage, 1}, relay, {}, restored));
			send(0, restored + 1, true, true);
			send(1, restored + 2, true, true);
			for (unsigned side = 0; side < 2; ++side)
				check(links[side].apply({identities[side], 2, operation::commit, 1}, {}, {}, restored + 3));
			// The first inputs over the committed relay echo each side's sends.
			send(0, restored + 4, true, false);
			send(1, restored + 5, true, false);
			for (unsigned side = 0; side < 2; ++side)
			{
				check(!links[side].get().recovering && links[side].get().active == relay && links[side].get().identity == identities[side]);
				check(peers[side].epoch() == identities[side].epoch && !links[side].expired(restored + 5));
				check(document(links[side], restored + 5).find("peerHeard")->truth);
			}
		}
}

// A loading screen runs without the other PC's words, so ten lost seconds leave a gap of 600 ticks. Both PCs then stand at the
// next barrier until it is closed, sending every 10 ms.
PBD_TEST(PbdPeerRecovery, EveryReportOfAGapLeftByALoadBringsItsNextWindow)
{
	constexpr std::uint32_t confirmed_before = 1000, gap = 600, last = confirmed_before + gap;
	constexpr std::uint64_t one_way_us = 25'000, step_us = 10'000;
	pbd::peer_recovery::input_windows windows;
	std::uint64_t now = 1'000'000;
	// Sent while nothing arrives: one boundary each 16.7 ms.
	const auto progress_before = now;
	for (std::uint32_t tick = confirmed_before + 1; tick <= last; ++tick, now += 16'667)
		windows.choose(tick, tick, confirmed_before, progress_before, now);

	const auto back = now;
	std::vector<bool> arrived(last + 1);
	std::deque<std::pair<std::uint64_t, std::pair<std::uint32_t, std::uint32_t>>> words;
	std::deque<std::pair<std::uint64_t, std::uint32_t>> reports;
	std::uint32_t receiver_has = confirmed_before, reported = confirmed_before;
	auto progress = progress_before;
	while (receiver_has < last && now - back < 60'000'000)
	{
		while (!words.empty() && words.front().first <= now)
		{
			for (auto tick = words.front().second.first; tick <= std::min(last, words.front().second.second); ++tick)
				arrived[tick] = true;
			words.pop_front();
		}
		while (receiver_has < last && arrived[receiver_has + 1])
			++receiver_has;
		reports.emplace_back(now + one_way_us, receiver_has);
		while (!reports.empty() && reports.front().first <= now)
		{
			if (reports.front().second > reported)
			{
				reported = reports.front().second;
				progress = now;
			}
			reports.pop_front();
		}
		words.emplace_back(now + one_way_us, windows.choose(last, last, static_cast<std::int32_t>(reported), progress, now));
		now += step_us;
	}
	const auto waited_ms = (now - back) / 1000;
	check(receiver_has == last && waited_ms < 5000, "the connection was back, and the players went on waiting for 250 ms per window");
}

// A lead longer than a datagram on a slow link is no gap: without a stall no older window is sent.
PBD_TEST(PbdPeerRecovery, AClosedGapEndsItsResends)
{
	pbd::peer_recovery::input_windows windows;
	check(windows.choose(200, 200, 100, 1'000, 300'000).first == 101);
	std::uint64_t now = 300'000;
	unsigned older = 0;
	for (std::uint32_t tick = 201; tick < 400; ++tick, now += 16'667)
		older += windows.choose(tick, tick, static_cast<std::int32_t>(tick) - 30, now, now).second != tick;
	check(older < 10, "resends went on after the gap was closed");
}
