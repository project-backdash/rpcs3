#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_session_health.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <cstdint>
#include <optional>

using pbd::test::check;
using pbd::test::check_bytes;

PBD_TEST(PbdSessionHealth, RoundProgressIsOptionalAndFitsTheFixedHealthPage)
{
	using namespace pbd::session_health;
	const auto none = [](const std::optional<progress>& value)
	{
		return progress_fields(value).text() == "{}";
	};
	check(none({}), "missing native rounds were invented as a tied score");
	check(none(progress{0, {0, 0}}) && none(progress{65536, {0, 0}}), "an invalid game number became health evidence");
	check(none(progress{1, {5, 0}}), "an impossible unfinished round count became health evidence");
	const auto fields = progress_fields(progress{65535, {4, 3}});
	const auto decoded = pbd::json::json_parser(pbd::json::object_writer{}.string("type", "health").fields(fields).text()).parse();
	check(decoded.value.has_value(), "native round observations are not valid JSON");
	const auto* round_progress = decoded.value->find("progress");
	check(round_progress != nullptr, "native round observations are missing");
	std::uint32_t number = 0;
	check(pbd::json::number32(round_progress->find("gameNumber"), 1, 65535, number) && number == 65535,
		"native round observations lost the game number");
	const auto* wins = round_progress->find("roundWins");
	check(wins != nullptr, "native round observations lost the round wins");
	check(pbd::json::number32(wins->find("left"), 0, 4, number) && number == 4,
		"native round observations lost the left wins");
	check(pbd::json::number32(wins->find("right"), 0, 4, number) && number == 3,
		"native round observations lost the right wins");
	check(snapshot(pbd::json::object_writer{}
					   .string("type", "health")
					   .integer("schema", 1)
					   .integer("sequence", 1)
					   .string("state", "waiting")
					   .integer("idle_ms", 90000)
					   .fields(fields)
					   .line())
			  .has_value(),
		"round progress outgrew the allocated health page");
}

PBD_TEST(PbdSessionHealth, ARowHasTheLinkAndTheScoreOnlyWithAnotherPc)
{
	using namespace pbd::session_health;
	const std::string network = "{\"keyEpoch\":1,\"sessionId\":\"a\\\"b\",\"recovering\":false}";
	check_bytes(health_row(18446744073709551615u, "waiting", 4294967296u, std::nullopt, progress{1, {0, 0}}),
		"{\"type\":\"health\",\"schema\":1,\"sequence\":18446744073709551615,\"state\":\"waiting\",\"idle_ms\":4294967296}\n");
	check_bytes(health_row(2, "running", 0, network, progress{65535, {4, 3}}),
		"{\"type\":\"health\",\"schema\":1,\"sequence\":2,\"state\":\"running\",\"idle_ms\":0,\"network\":{\"keyEpoch\":1,\"sessionId\":\"a\\\"b\","
		"\"recovering\":false},\"progress\":{\"gameNumber\":65535,\"roundWins\":{\"left\":4,\"right\":3}}}\n");
}

PBD_TEST(PbdSessionHealth, AdvancingFightDoesNotBecomeAPeerWait)
{
	pbd::session_health::activity health;
	for (std::uint32_t boundary = 1; boundary <= 6000; ++boundary)
	{
		const auto now = std::uint64_t{boundary} * 16'666'667;
		check(health.observe(boundary, now, true, false, false) == "running",
			"a progressing fight was reported as a peer wait");
		check(health.observe(boundary, now + 4'000'000, true, false, false) == "running",
			"sampling between two boundary publications reported a peer wait");
	}
}

PBD_TEST(PbdSessionHealth, FrozenPublicationsRemainWaitingDespiteFreshHealthPolls)
{
	pbd::session_health::activity health;
	check(health.observe(42, 0, true, false, false) == "running", "initial fight activity was lost");
	check(health.observe(42, 999'999'999, true, false, false) == "running", "a subsecond frame wait became a path fault");
	for (std::uint64_t second = 1; second <= 120; ++second)
		check(health.observe(42, second * 1'000'000'000, true, false, false) == "waiting",
			"repeated health sampling renewed a game with no advancing boundaries");
	check(health.observe(43, 120'001'000'000, true, false, false) == "running", "actual resumed progress did not clear waiting");
}

PBD_TEST(PbdSessionHealth, NetworkRecoveryRequiresResumedGameProgress)
{
	pbd::session_health::activity health;
	check(health.observe(42, 0, true, false, false) == "running", "initial fight was not running");
	check(health.observe(43, 100'000'000, true, true, true) == "waiting", "an active recovery was hidden by pause or advancing inputs");
	check(health.observe(43, 60'000'000'000, true, false, true) == "waiting", "a minute-long outage was reported healthy");
	check(health.observe(43, 60'100'000'000, true, false, false) == "waiting", "a cleared network flag invented resumed game progress");
	check(health.observe(44, 60'200'000'000, true, false, false) == "running", "confirmed advancement did not recover the same game");
}

PBD_TEST(PbdSessionHealth, LoadingAndIntentionalPausesStayDistinct)
{
	pbd::session_health::activity health;
	check(health.observe(0, 0, false, false, false) == "loading", "boot became an established path fault");
	check(health.observe(0, 60'000'000'000, false, false, false) == "loading", "a slow boot became an established path fault");
	check(health.observe(1, 61'000'000'000, true, false, false) == "running", "first battle publication was lost");
	check(health.observe(1, 120'000'000'000, true, true, false) == "paused", "an intentional menu hold became a peer wait");
	check(health.observe(1, 120'010'000'000, true, false, false) == "running", "resuming a menu hold falsely reported an outage");
	check(health.observe(1, 121'000'000'000, true, false, false) == "waiting", "a frozen game after a pause renewed forever");
}

PBD_TEST(PbdSessionHealth, QuietTimeRestartsWhenAPauseOrMenuHoldEnds)
{
	pbd::session_health::quiet_clock quiet;
	check(!quiet.held() && quiet.since(5) == 5, "a fresh clock invented a hold");
	quiet.observe(true, false, false, 10);
	check(quiet.held() && quiet.since(5) == 5, "a paused emulator was not held");
	quiet.observe(false, false, false, 20);
	check(!quiet.held() && quiet.since(5) == 20 && quiet.since(30) == 30, "resuming did not restart the quiet time");
	quiet.observe(false, false, true, 40);
	check(quiet.held(), "an open in-game menu was not held");
	quiet.observe(false, false, false, 50);
	check(!quiet.held() && quiet.since(30) == 50, "closing the menu did not restart the quiet time");
	quiet.observe(false, false, false, 60);
	check(quiet.since(30) == 50, "a free-running game restarted the quiet time");
}

PBD_TEST(PbdSessionHealth, ParkedStandbyStaysHeldUntilActivation)
{
	constexpr std::uint64_t second = 1'000'000'000;
	pbd::session_health::quiet_clock quiet;
	pbd::session_health::activity health;
	// Parked at boundary 0: the standby pauses the emulator and waits for its set.
	quiet.observe(true, true, false, 9 * second);
	check(health.observe(0, 9 * second, false, quiet.held(), false) == "paused", "a parked standby was not held");
	// Something resumed the emulator while the standby still waits, parked, inside its boundary call.
	quiet.observe(false, true, false, 127 * second);
	quiet.observe(false, true, false, 274 * second);
	check(health.observe(0, 274 * second, false, quiet.held(), false) == "paused", "resuming the emulator released a parked standby");
	// Activation unparks it; the quiet time starts there, not at the earlier resume.
	const auto activated = 274 * second + 1'000'000;
	quiet.observe(false, false, false, activated);
	check(!quiet.held() && quiet.since(0) == activated, "activation did not restart the quiet time");
	check(health.observe(0, activated, false, quiet.held(), false) == "loading", "an activated standby did not report loading");
}

PBD_TEST(PbdSessionHealth, AStalledGameWithALivePeerStopsAfterSixtySeconds)
{
	using namespace pbd::session_health;
	constexpr std::uint64_t second = 1'000'000'000, second_us = 1'000'000;
	// The last boundary call ended at 100 s; the other PC's input keeps arriving every 16 ms.
	const auto at = [&](std::uint64_t now_ns, std::uint64_t peer_heard_us)
	{
		return stall_facts{.idle = true,
			.battle = true,
			.held = false,
			.boundary_seen = true,
			.quiet_from_ns = 100 * second,
			.now_ns = now_ns,
			.peer_heard_us = peer_heard_us,
			.now_us = now_ns / 1000};
	};
	check(!stalled(at(160 * second - 1, 160 * second_us - 16'000)), "a game stopped for less than 60 s was ended");
	check(stalled(at(160 * second, 160 * second_us - 16'000)), "a game stopped for 60 s with a live peer kept waiting");
	check(stalled(at(160 * second, 160 * second_us + 5)), "input stamped just after the clock read did not count as heard");
	auto facts = at(187 * second, 187 * second_us - 16'000);
	facts.idle = false;
	check(!stalled(facts), "a wait inside the boundary call was ended by the stall watch instead of its own timeouts");
	facts = at(187 * second, 187 * second_us - 16'000);
	facts.battle = false;
	check(!stalled(facts), "a load outside battle was ended as a stall");
	facts = at(187 * second, 187 * second_us - 16'000);
	facts.boundary_seen = false;
	check(!stalled(facts), "a game that never reached its first boundary was ended as a stall");
}

PBD_TEST(PbdSessionHealth, FreshTrafficAfterSuspensionDoesNotProveAGameStall)
{
	using namespace pbd::session_health;
	constexpr std::uint64_t second = 1'000'000'000, last = 100 * second;
	const auto check_at = [&](quiet_clock& quiet, std::uint64_t now)
	{
		quiet.observe(false, false, false, now);
		return stalled({.idle = true,
			.battle = true,
			.boundary_seen = true,
			.quiet_from_ns = quiet.since(last),
			.now_ns = now,
			.peer_heard_us = now / 1000 - 1,
			.now_us = now / 1000});
	};
	quiet_clock continuous, suspended;
	check(!check_at(suspended, last));
	for (unsigned i = 0; i <= 60; ++i)
		check(check_at(continuous, last + i * second) == (i == 60));
	// The receiver ran first after the whole process resumed. The owner has not run yet.
	const auto resumed = last + 61 * second;
	for (unsigned i = 0; i <= 60; ++i)
		check(check_at(suspended, resumed + i * second) == (i == 60));
}

PBD_TEST(PbdSessionHealth, ASilentPeerIsLeftToTheSilenceWatch)
{
	using namespace pbd::session_health;
	constexpr std::uint64_t second = 1'000'000'000, second_us = 1'000'000;
	const auto at = [&](std::uint64_t peer_heard_us)
	{
		return stall_facts{.idle = true,
			.battle = true,
			.held = false,
			.boundary_seen = true,
			.quiet_from_ns = 100 * second,
			.now_ns = 170 * second,
			.peer_heard_us = peer_heard_us,
			.now_us = 170 * second_us};
	};
	check(stalled(at(170 * second_us - peer_silence_us + 1)), "a peer heard inside the silence limit was treated as silent");
	check(!stalled(at(170 * second_us - peer_silence_us)), "a peer outside the recent-input window was blamed on this game");
	check(!stalled(at(105 * second_us)), "a long-silent peer was blamed on this game");
	check(!stalled(at(0)), "a session without a fail-stop receiver, or a peer never heard, was ended as a stall");
}

PBD_TEST(PbdSessionHealth, APausedOrParkedHoldIsNeverAStall)
{
	using namespace pbd::session_health;
	constexpr std::uint64_t second = 1'000'000'000;
	const auto facts = [&](const quiet_clock& quiet, std::uint64_t last_callback_ns, std::uint64_t now_ns)
	{
		return stall_facts{.idle = true,
			.battle = true,
			.held = quiet.held(),
			.boundary_seen = true,
			.quiet_from_ns = quiet.since(last_callback_ns),
			.now_ns = now_ns,
			.peer_heard_us = now_ns / 1000 - 16'000,
			.now_us = now_ns / 1000};
	};
	for (const bool parked : {false, true})
	{
		quiet_clock quiet;
		// Last boundary at 100 s; paused (or parked) at 101 s for a minute while the peer keeps sending.
		quiet.observe(!parked, parked, false, 101 * second);
		check(!stalled(facts(quiet, 100 * second, 161 * second)), "a held game was ended as a stall");
		// The hold ends at 161 s: the quiet time restarts there.
		quiet.observe(false, false, false, 161 * second);
		check(!stalled(facts(quiet, 100 * second, 220 * second)), "the quiet time before the hold counted toward a stall");
		check(stalled(facts(quiet, 100 * second, 221 * second)), "a game stopped 60 s after its hold ended kept waiting");
	}
}

PBD_TEST(PbdSessionHealth, FixedExtentAndChecksumSurviveSequenceGrowth)
{
	using namespace pbd::session_health;
	check(checksum("hello") == 0x4f9f2cabu, "snapshot checksum disagrees with the FNV-1a32 reader contract");
	check(!snapshot("") && !snapshot(std::string(snapshot_bytes, 'x')), "invalid snapshot size was accepted");
	// The same allocated page can carry every one-second observation of a three-hour session.
	page allocated;
	for (unsigned sequence = 1; sequence <= 10801; ++sequence)
	{
		const std::string payload = "{\"type\":\"health\",\"schema\":1,\"sequence\":" + std::to_string(sequence) +
		                            ",\"state\":\"paused\",\"idle_ms\":100000}\n";
		const auto encoded = snapshot(payload);
		check(encoded.has_value(), "three hours of heartbeat sequence growth exceeded its fixed page");
		allocated = *encoded;
		const std::string_view bytes(allocated.data(), allocated.size());
		check(bytes.size() == 4096 && bytes.substr(0, 13) == "PBD-HEALTH-1\n", "snapshot changed its allocated extent or magic");
		const auto length = std::stoul(std::string(bytes.substr(13, 8)), nullptr, 16);
		const auto expected = std::stoul(std::string(bytes.substr(22, 8)), nullptr, 16);
		check(length == payload.size() && bytes.substr(header_bytes, length) == payload, "snapshot lost its current owner facts");
		check(expected == checksum(bytes.substr(header_bytes, length)), "snapshot payload and envelope were torn");
		allocated[header_bytes + length / 2] ^= 1;
		check(expected != checksum(std::string_view(allocated.data() + header_bytes, length)), "a torn payload could refresh the heartbeat");
	}
}

PBD_TEST(PbdSessionHealth, AQuietFriendCanResumeForAMinute)
{
	using namespace pbd::session_health;
	constexpr std::uint64_t heard = 1'000'000;
	check(!receiver_silent(heard, heard + 10'000'000));
	check(!receiver_silent(heard, heard + 59'999'999));
	check(receiver_silent(heard, heard + 60'000'000));
	check(!receiver_silent(0, heard + 60'000'000));
	check(!receiver_silent(heard + 1, heard));
}
