#include "failing_allocations.h"
#include "pbd_test.h"
#include "test_switches.h"

#include "Emu/PBD/core/session/pbd_fight_timing.h"

#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>

using pbd::test::check;
using pbd::test::counted_allocations;
using pbd::test::counting_allocations;

PBD_TEST(PbdFightTiming, TheFirstFlipAfterABindReadsItsSwitchesWithoutAllocating)
{
	pbd::test::test_switches switches{{"PBD_SESSION", "1"}, {"PBD_PEER_LIVE", "1"}, {"PBD_SET_CHANNEL", "set"},
		{"PBD_PRESENT_IDENTITY_QUEUE_TAG", "0"}};
	bool timed = false, tagged = false;
	{
		const pbd::test::failing_allocations fail;
		timed = pbd::fight_timing::requested();
		tagged = pbd::configuration::current().launch().queue_tags;
	}
	check(timed && tagged);
	switches.set("PBD_PEER_LIVE", "0");
	check(!pbd::fight_timing::requested() && !pbd::configuration::current().launch().queue_tags);
	switches.set("PBD_PRESENT_IDENTITY_QUEUE_TAG", "1");
#ifdef PBD_DIAGNOSTIC_BUILD
	check(!pbd::fight_timing::requested() && pbd::configuration::current().launch().queue_tags);
#else
	check(!pbd::fight_timing::requested() && !pbd::configuration::current().launch().queue_tags);
#endif
}

PBD_TEST(PbdFightTiming, OnlyDeliveredForwardFightIntervalsCount)
{
	pbd::fight_timing::counter value;
	constexpr auto period = pbd::fight_timing::counter::period_ns;
	for (unsigned frame = 0; frame < 6; ++frame)
	{
		value.forward(7, frame, frame > 0 && frame < 5);
		value.produced(7, frame);
	}
	for (unsigned frame = 1; frame < 5; ++frame)
		value.delivered(7, frame, 1'000'000'000 + frame * period, true, true, true);
	const auto measured = value.take(7, 0, 6);
	check(measured && measured->fight_frames == 3 && measured->on_time_frames == 3);
	check(!value.take(7, 0, 6));
}

PBD_TEST(PbdFightTiming, CorrectionsCostTimeWithoutInventingForwardFrames)
{
	pbd::fight_timing::counter value;
	constexpr auto period = pbd::fight_timing::counter::period_ns;
	constexpr std::uint64_t start = 1'000'000'000;
	for (unsigned frame = 0; frame < 5; ++frame)
	{
		value.forward(7, frame, true);
		value.produced(7, frame);
	}
	value.forward(7, 0, true);
	value.produced(7, 0);
	value.delivered(7, 0, start, true, true, true);
	value.delivered(7, 0, start + period, false, true, true);
	value.delivered(7, 1, start + 2 * period, true, true, true);
	value.delivered(7, 2, start + 3 * period, true, true, true);
	value.delivered(7, 4, start + 5 * period, true, true, true);
	const auto measured = value.take(7, 0, 5);
	check(measured && measured->fight_frames == 4 && measured->on_time_frames == 2);
}

PBD_TEST(PbdFightTiming, ApplicationDispatchesWithoutARenderAreNotInventedFightFrames)
{
	pbd::fight_timing::counter value;
	constexpr auto period = pbd::fight_timing::counter::period_ns;
	for (unsigned boundary = 0; boundary < 10; ++boundary)
	{
		value.forward(7, boundary, true);
		if (boundary % 2 == 0)
		{
			value.produced(7, boundary);
			value.delivered(7, boundary, 1'000'000'000 + boundary / 2 * period, true, true, true);
		}
	}
	const auto measured = value.take(7, 0, 10);
	check(measured && measured->fight_frames == 4 && measured->on_time_frames == 4);
}

PBD_TEST(PbdFightTiming, BetweenRoundTimeIsOutsideTheFightMeasurement)
{
	pbd::fight_timing::counter value;
	constexpr auto period = pbd::fight_timing::counter::period_ns;
	for (unsigned boundary = 0; boundary < 5; ++boundary)
	{
		value.forward(7, boundary, boundary != 2);
		value.produced(7, boundary);
	}
	value.delivered(7, 0, 1'000'000'000, true, true, true);
	value.delivered(7, 1, 1'000'000'000 + period, true, true, true);
	value.delivered(7, 3, 20'000'000'000, true, true, true);
	value.delivered(7, 4, 20'000'000'000 + period, true, true, true);
	const auto measured = value.take(7, 0, 5);
	check(measured && measured->fight_frames == 2 && measured->on_time_frames == 2);
}

PBD_TEST(PbdFightTiming, MissingHiddenOrUnprovedDeliveryStaysUnknown)
{
	for (const unsigned failure : {0u, 1u, 2u, 3u})
	{
		pbd::fight_timing::counter value;
		value.forward(7, 0, true);
		value.produced(7, 0);
		value.forward(7, 1, true);
		value.produced(7, 1);
		if (failure)
		{
			value.delivered(7, 0, 100, true, true, true);
			value.delivered(7, 1, failure == 3 ? 99 : 200, true, failure != 1, failure != 2);
		}
		check(!value.take(7, 0, 2));
	}
}

PBD_TEST(PbdFightTiming, NewGameAndNewEmulationKeepTheirOwnClock)
{
	pbd::fight_timing::counter value;
	constexpr auto period = pbd::fight_timing::counter::period_ns;
	for (unsigned game = 0; game < 2; ++game)
	{
		for (unsigned frame = 0; frame < 4; ++frame)
		{
			const auto boundary = game * 10 + frame;
			value.forward(7, boundary, true);
			value.produced(7, boundary);
			value.delivered(7, boundary, 1'000'000'000ull * (game + 1) + frame * period, true, true, true);
		}
		const auto measured = value.take(7, game * 10, game * 10 + 4);
		check(measured && measured->fight_frames == 3 && measured->on_time_frames == 3);
	}
	for (unsigned frame = 0; frame < 3; ++frame)
	{
		value.forward(8, frame, true);
		value.produced(8, frame);
		value.delivered(7, frame, 1, true, true, true);
		value.delivered(8, frame, 2'000'000'000 + frame * period, true, true, true);
	}
	check(!value.take(7, 0, 3));
	const auto measured = value.take(8, 0, 3);
	check(measured && measured->fight_frames == 2 && measured->on_time_frames == 2);
}

PBD_TEST(PbdFightTiming, TimestampAllowanceDoesNotCertifyASlowerSteadyRate)
{
	for (const std::uint64_t interval : {16'683'333ull, 18'000'000ull})
	{
		pbd::fight_timing::counter value;
		for (unsigned frame = 0; frame < 600; ++frame)
		{
			value.forward(7, frame, true);
			value.produced(7, frame);
			value.delivered(7, frame, 1'000'000'000 + frame * interval, true, true, true);
		}
		const auto measured = value.take(7, 0, 600);
		check(measured && measured->fight_frames == 599);
		if (interval == 16'683'333)
			check(measured->on_time_frames * 100 >= measured->fight_frames * 97);
		else
			check(measured->on_time_frames * 100 < measured->fight_frames * 70);
	}
}

// One game of a set as the game and render threads time it: an intro, a first round in which three updates draw
// nothing, two frames shown 5 and 12 ms late, a dropped frame, a repeated delivery and a re-run image, a break, a clean
// second round and the closing replay. Fight frames are shown on the 60 Hz grid with up to 0.6 ms of jitter.
static void time_set_game(pbd::fight_timing::counter& value, std::uint64_t epoch, std::uint32_t origin, std::uint64_t start)
{
	constexpr std::uint64_t period = pbd::fight_timing::counter::period_ns, ms = 1'000'000;
	std::uint64_t ordinal = 0;
	for (std::uint32_t tick = 0; tick < 640; ++tick)
	{
		const std::uint32_t boundary = origin + tick;
		const bool first_round = tick >= 20 && tick < 320, second_round = tick >= 380 && tick < 620;
		value.forward(epoch, boundary, first_round || second_round);
		if (first_round && tick % 100 == 40)
			continue;
		value.produced(epoch, boundary);
		if (!first_round && !second_round)
		{
			// Shown but never timed; the next fight phase counts its frames from zero.
			value.delivered(epoch, boundary, start + tick * period, true, true, true);
			ordinal = 0;
			continue;
		}
		std::uint64_t shown = start + (first_round ? 20 : 380) * period + ordinal * period + ordinal % 4 * 200'000;
		if (first_round && ordinal == 100)
			shown += 5 * ms;
		if (first_round && ordinal == 200)
			shown += 12 * ms;
		if (first_round && ordinal == 160)
			value.delivered(epoch, boundary, shown, false, true, true);
		if (!first_round || ordinal != 250)
			value.delivered(epoch, boundary, shown, true, true, true);
		if (first_round && ordinal == 150)
			value.delivered(epoch, boundary, shown + period / 2, true, true, true);
		++ordinal;
	}
}

// A set's counts are pinned, and timing it allocates nothing per frame: the game and render threads share the
// counter's lock, so neither may wait on the heap inside it.
PBD_TEST(PbdFightTiming, ASetIsTimedExactlyWithoutAllocatingPerFrame)
{
	constexpr auto period = pbd::fight_timing::counter::period_ns;
	pbd::fight_timing::counter value;
	for (std::uint32_t game = 0; game < 2; ++game)
	{
		counting_allocations = true;
		time_set_game(value, 7, game * 1000, 1'000'000'000 + game * 1000 * period);
		const auto measured = value.take(7, game * 1000, game * 1000 + 640);
		counting_allocations = false;
		const std::size_t allocations = std::exchange(counted_allocations, 0);
		check(measured && measured->fight_frames == 535 && measured->on_time_frames == 532,
			"two late frames and one dropped frame are the only fight frames not on time");
		const auto gaps = value.last_gaps();
		check(!gaps.unproved && !gaps.hidden && !gaps.out_of_order, "every timed frame was proved, shown and in order");
		check(allocations <= (game ? 0u : 2u), "only the first fight sets up the frame and span lists");
	}
}

PBD_TEST(PbdFightTiming, AnUntimedGameSaysWhy)
{
	pbd::fight_timing::counter value;
	constexpr auto period = pbd::fight_timing::counter::period_ns;
	constexpr std::uint64_t start = 1'000'000'000;
	for (unsigned frame = 0; frame < 5; ++frame)
	{
		value.forward(7, frame, true);
		value.produced(7, frame);
	}
	value.delivered(7, 0, start, true, true, true);
	value.delivered(7, 1, start + period, true, false, true);
	value.delivered(7, 2, start + 2 * period, true, true, false);
	value.delivered(7, 3, start - 1, true, true, true);
	check(!value.take(7, 0, 5));
	const auto gaps = value.last_gaps();
	check(gaps.unproved == 1 && gaps.hidden == 1 && gaps.out_of_order == 1);

	// A game left without a result does not count its gaps towards the next one.
	value.forward(8, 0, true);
	value.produced(8, 0);
	value.delivered(8, 0, start, true, true, false);
	value.forward(9, 0, true);
	value.produced(9, 0);
	value.delivered(9, 0, start, true, false, true);
	check(!value.take(9, 0, 1));
	check(value.last_gaps().unproved == 1 && value.last_gaps().hidden == 0);
}

PBD_TEST(PbdFightTiming, AGameThatLostItsLabelsIsNotScoredByItsOpeningFrames)
{
	pbd::fight_timing::counter value;
	constexpr auto period = pbd::fight_timing::counter::period_ns;
	constexpr std::uint64_t start = 1'000'000'000;
	for (unsigned frame = 0; frame < 5; ++frame)
	{
		value.forward(7, frame, true);
		if (frame < 2)
		{
			value.produced(7, frame);
			value.delivered(7, frame, start + frame * period, true, true, true);
		}
		else
			value.unlabelled(7, frame);
	}
	check(!value.take(7, 0, 5));
	time_set_game(value, 7, 5, start + 100 * period);
	check(value.take(7, 5, 645).has_value(), "the next game is timed again");
}

PBD_TEST(PbdFightTiming, NestedAllocationFailuresRestoreTheOuterThreshold)
{
	void* block = nullptr;
	{
		const pbd::test::failing_allocations outer(512);
		{
			const pbd::test::failing_allocations inner;
		}
		block = ::operator new(512, std::nothrow);
	}
	const bool failed = !block;
	::operator delete(block);
	check(failed);
}

PBD_TEST(PbdFightTiming, ClockExhaustionDoesNotAllocateOnDelivery)
{
	pbd::fight_timing::counter value;
	value.forward(7, 0, false);
	counted_allocations = 0;
	counting_allocations = true;
	for (unsigned i = 0; i < 200; ++i)
	{
		value.forward(7, i, i % 2 == 0);
		value.produced(7, i);
		value.delivered(7, i, i + 1, true, true, true);
	}
	counting_allocations = false;
	check(std::exchange(counted_allocations, 0) == 0);
	check(!value.take(7, 0, 200) && value.last_gaps().incomplete);
}

PBD_TEST(PbdFightTiming, ASetWithoutMemoryForItsTimingPlaysOn)
{
	constexpr auto period = pbd::fight_timing::counter::period_ns;
	for (const std::size_t failing : {std::size_t{100'000}, std::size_t{1}})
	{
		pbd::fight_timing::counter value;
		{
			pbd::test::failing_allocations none(failing);
			time_set_game(value, 7, 0, 1'000'000'000);
		}
		check(!value.take(7, 0, 640), "a game without its frames has no timing");
		// The next session has the memory again.
		time_set_game(value, 8, 0, 1'000'000'000 + 1000 * period);
		check(value.take(8, 0, 640).has_value());
	}
}
