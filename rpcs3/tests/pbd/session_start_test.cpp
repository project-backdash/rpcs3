#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_session_start.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <array>

namespace start = pbd::session_start;
using pbd::test::check;

PBD_TEST(PbdSessionStart, CounterOffsetsRecoverTheWholeUnsignedRange)
{
	using namespace pbd::session_start;
	for (const std::uint32_t actual : {0u, 7u, 0x7fffffffu, 0xffffffffu})
	{
		const auto offset = counter_offset(actual, 122, 56443);
		pbd::test::check(122u + 56443u + static_cast<std::uint32_t>(offset) == actual);
	}
}

PBD_TEST(PbdSessionStart, InputCounterCanRestartTwiceInOneBoundary)
{
	using pbd::session_start::input_counter_restarted;
	pbd::test::check(input_counter_restarted(0, 0, true));
	pbd::test::check(input_counter_restarted(10, 0, true));
	pbd::test::check(input_counter_restarted(10, 1, true));
	pbd::test::check(input_counter_restarted(10, 0, false));
	pbd::test::check(!input_counter_restarted(0, 1, true));
	pbd::test::check(!input_counter_restarted(10, 11, true));
	pbd::test::check(!input_counter_restarted(10, 10, false));
	pbd::test::check(!input_counter_restarted(10, 7, true));
}

PBD_TEST(PbdSessionStart, OneSceneSampleGovernsTheConfirmedWordOnBothPeers)
{
	const auto scene = pbd::supported_game::scene::round_play;
	const auto applied = start::filter(0x0840, {scene, 5, true}, false, pbd::supported_game::battle_scene(scene));
	check(applied.word == 0x0040 && applied.suppressed);
	const auto menu = start::filter(0x0840, {pbd::supported_game::scene::character_select, 5, true}, true, false);
	check(menu.word == 0x0840 && !menu.suppressed);
}

PBD_TEST(PbdSessionStart, StartReachesOnlyThePresentations)
{
	for (const auto scene : {16u, 17u})
	{
		for (const auto pending : {0u, 1u, 2u, 9u, 10u, 11u, 12u})
		{
			const auto input = start::filter(0x0840, {scene, pending, true}, false);
			check(input.word == 0x0840 && !input.suppressed, "A fresh presentation press retains Start and Cross");
		}
		for (const auto pending : {3u, 4u, 5u, 6u, 7u, 8u, 13u, 32u, 33u, 34u, 35u, 37u, ~0u})
		{
			const auto input = start::filter(0x0840, {scene, pending, true}, false);
			check(input.word == 0x0040 && input.suppressed, "Fight, KO, round calls and unknown phases remove only Start");
		}
	}
	check(start::filter(0x0800, {17, 5, true}, false).suppressed,
		"The first upcoming fight update blocks Start even before its battle counter advances");
	check(!start::filter(0x0800, {17, 1, true}, false).suppressed,
		"An upcoming intro accepts Start independently of the completed update's counter");
}

PBD_TEST(PbdSessionStart, AFreshStartSkipsTheRoundReplay)
{
	bool suppressed = start::filter(0x0800, {17, 8, true}, false).suppressed;
	check(start::filter(0x0800, {17, 9, true}, suppressed).word == 0,
		"A Start held through KO setup stays withheld during its replay");
	suppressed = start::filter(0, {17, 9, true}, suppressed).suppressed;
	check(start::filter(0x0840, {17, 9, true}, suppressed).word == 0x0840,
		"Either port can send a fresh Start to the stock round replay without altering attacks");
	check(start::filter(0x0800, {17, 4, true}, false).word == 0,
		"Replay Start is removed when the upcoming dispatcher returns to the round call");
	check(start::filter(0x0800, {17, 5, true}, false).word == 0,
		"Replay Start is removed when the upcoming dispatcher returns to fighting");
	check(start::filter(0x0800, {17, 9, false}, false).word == 0,
		"An unreadable round replay phase cannot permit Start");
}

PBD_TEST(PbdSessionStart, AHeldStartIsKeptBackUntilItsReleaseOnEachPort)
{
	std::array<bool, 2> suppressed{};
	const auto apply = [&](unsigned port, std::uint16_t word, const start::phase& next)
	{
		const auto input = start::filter(word, next, suppressed[port]);
		suppressed[port] = input.suppressed;
		return input.word;
	};
	check(apply(0, 0x0800, {17, 5, true}) == 0, "Left fight Start is blocked");
	check(apply(0, 0x0800, {17, 10, true}) == 0, "A held fight Start cannot become an unrequested win skip");
	check(apply(1, 0x0800, {17, 10, true}) == 0x0800, "Right fresh Start skips independently");
	check(apply(0, 0x0040, {17, 10, true}) == 0x0040, "Releasing Start preserves other buttons");
	check(apply(0, 0x0800, {17, 10, true}) == 0x0800, "A fresh win Start after release reaches the game");
	check(apply(0, 0x0800, {17, 5, true}) == 0, "Held intro Start is removed at the first fight dispatch");
	check(apply(0, 0, {17, 5, true}) == 0 && !suppressed[0], "A neutral fight input clears the latch");
	check(apply(0, 0x0800, {17, 2, true}) == 0x0800, "A fresh later intro Start is permitted");
}

PBD_TEST(PbdSessionStart, AnUnknownSceneKeepsOnlyStartBack)
{
	for (const auto scene : {0u, 3u, 8u, 12u, 44u, ~0u})
		check(start::filter(0x0800, {scene, 1, true}, false).suppressed, "An unrelated scene cannot open Start");
	check(start::filter(0x0800, {17, 1, false}, false).suppressed, "An unreadable phase blocks Start");
	for (unsigned word = 0; word <= 0xffff; ++word)
	{
		const auto first = start::filter(static_cast<std::uint16_t>(word), {17, 5, true}, false);
		check(first.word == (word & ~static_cast<unsigned>(pbd::pad_bits::start)), "Fight filtering preserves every unrelated input bit");
	}
}

PBD_TEST(PbdSessionStart, AConfirmedDecisionIsLoggedWithItsBoundary)
{
	using pbd::json::boolean;
	using pbd::json::json_parser;
	using pbd::json::number32;
	std::uint32_t boundary = 0, port = 0, pending = 0;
	bool masked = false, verified = false, confirmed = false;
	start::confirmed_input value{42, 1, 0x0800, 0x0800, {17, 10, true}, {}, {}};
	check(start::describe(value).find(R"("counter":null,"counter_after":null)") != std::string::npos);
	auto decision = json_parser(start::describe(value)).parse();
	check(decision.value, "The Start decision is valid JSON");
	const auto* type = decision.value->find("type");
	check(type && type->kind == pbd::json::json_kind::string && type->text == "start_skip");
	check(number32(decision.value->find("boundary"), 0, ~0u, boundary) && boundary == 42,
		"The journal binds the actual win input to its confirmed boundary");
	check(number32(decision.value->find("port"), 0, 1, port) && port == 1);
	check(boolean(decision.value->find("masked"), masked) && !masked);
	check(number32(decision.value->find("phase"), 0, ~0u, pending) && pending == 10);
	check(boolean(decision.value->find("phase_read"), verified) && verified);
	check(boolean(decision.value->find("confirmed"), confirmed) && confirmed);
	value.applied = 0;
	decision = json_parser(start::describe(value)).parse();
	check(decision.value);
	check(boolean(decision.value->find("masked"), masked) && masked,
		"A held Start removed in a permitted phase is reported from the game-seen word");
	value.next.pending = 9;
	value.applied = 0x0800;
	decision = json_parser(start::describe(value)).parse();
	check(decision.value);
	check(boolean(decision.value->find("masked"), masked) && !masked &&
			  number32(decision.value->find("phase"), 0, ~0u, pending) && pending == 9,
		"The confirmed journal reports the actual stock round replay press on the same input path");
	value.raw = value.applied = 0;
	check(start::describe(value).empty(), "A predicted press withdrawn by confirmed input produces no decision");
	value.raw = value.applied = 0x0040;
	check(start::describe(value).empty(), "An unrelated button produces no Start decision");
	value = {~0u, 0, 0x0800, 0, {17, ~0u, false}, {}, {}};
	decision = json_parser(start::describe(value)).parse();
	check(decision.value);
	check(number32(decision.value->find("boundary"), 0, ~0u, boundary) && boundary == ~0u,
		"The journal retains the full unsigned boundary identity");
	check(number32(decision.value->find("phase"), 0, ~0u, pending) && pending == ~0u &&
			  boolean(decision.value->find("phase_read"), verified) && !verified,
		"An unreadable native phase remains explicitly unverified");
}

PBD_TEST(PbdSessionStart, ConfirmedDecisionsNameTheInputCounterAtTheirBoundary)
{
	using pbd::json::boolean;
	using pbd::json::json_parser;
	using pbd::json::number32;
	std::uint32_t scene = 0, counter = 0, after = 0, pending = 0;
	bool restarted = true, masked = true;
	// The press one boundary before the round's counter restart, and the boundary the restart landed in.
	start::confirmed_input value{97244, 1, 0x0800, 0x0800, {17, 10, true}, 119, 120, false};
	auto decision = json_parser(start::describe(value)).parse();
	check(decision.value);
	check(number32(decision.value->find("scene"), 0, ~0u, scene) && scene == 17);
	check(number32(decision.value->find("counter"), 0, ~0u, counter) && counter == 119,
		"Both PCs report the input-side counter their boundary is anchored to");
	check(number32(decision.value->find("counter_after"), 0, ~0u, after) && after == 120);
	check(boolean(decision.value->find("counter_restart"), restarted) && !restarted);
	check(boolean(decision.value->find("masked"), masked) && !masked);
	value = {97245, 1, 0x0800, 0, {17, 5, true}, 0, 1, true};
	decision = json_parser(start::describe(value)).parse();
	check(decision.value);
	check(number32(decision.value->find("counter"), 0, ~0u, counter) && counter == 0 &&
			  number32(decision.value->find("counter_after"), 0, ~0u, after) && after == 1 &&
			  boolean(decision.value->find("counter_restart"), restarted) && restarted,
		"A restart accepted inside the boundary is named beside the decision it preceded");
	check(boolean(decision.value->find("masked"), masked) && masked &&
		  number32(decision.value->find("phase"), 0, ~0u, pending) && pending == 5);
}
