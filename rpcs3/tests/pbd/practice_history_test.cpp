#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_presentation.h"

#include <array>
#include <cstddef>
#include <cstdint>

using pbd::test::check;

PBD_TEST(PbdPracticeHistory, AHeldInputIsOneRowWithItsFrames)
{
	pbd::practice::history_tracker track;
	using pads = std::array<std::uint16_t, 2>;
	check(track.sample(100, pads{0x2080, 0x0040}), "first boundary must be sampled");
	check(track.inputs()[0].rows[0].mask == 0x2080 && track.inputs()[1].rows[0].mask == 0x0040, "ports must remain independent");
	check(!track.sample(100, pads{0x2010, 0}) && !track.sample(99, pads{0x2010, 0}), "duplicate and re-executed boundaries must be ignored");
	check(track.inputs()[0].count == 1 && track.inputs()[0].rows[0].frames == 1, "repeated boundary must not add history or held frames");
	check(!track.sample(101, pads{0x2010, 0}, false), "pause poll must not be sampled");
	check(track.sample(101, pads{0x2080, 0x0040}) && track.inputs()[0].rows[0].frames == 2, "resume at paused boundary must count exactly once");
	check(track.sample(102, pads{0x2010, 0}), "input edge must produce a new row");
	check(track.inputs()[0].count == 2 && track.inputs()[0].rows[0].frames == 1 &&
			  track.inputs()[0].rows[1].mask == 0x2080 && track.inputs()[0].rows[1].frames == 2,
		"newest input must retain previous held duration");
	check(track.inputs()[1].rows[0].mask == 0 && track.inputs()[1].rows[1].frames == 2, "neutral periods must be retained");
	check(track.sample(1000, pads{0x2010, 0}) && track.inputs()[0].rows[0].frames == 2, "unsampled boundary gaps must not invent held frames");
}

PBD_TEST(PbdPracticeHistory, ARestoreClearsBothHistories)
{
	using pads = std::array<std::uint16_t, 2>;
	pbd::practice::history_tracker track;
	track.sample(100, pads{0x2080, 0x0040});
	track.reset();
	check(track.inputs()[0].count == 0 && track.inputs()[1].count == 0, "restore must clear both histories");
	check(track.sample(10, pads{0xffff, 0x0f00}) && track.inputs()[0].rows[0].mask == 0xf0ff &&
			  track.inputs()[1].rows[0].mask == 0,
		"restore must accept earlier boundary and exclude system gestures");
}

PBD_TEST(PbdPracticeHistory, EachHistoryKeepsItsNewestSixteenRows)
{
	using pads = std::array<std::uint16_t, 2>;
	pbd::practice::history_tracker track;
	for (std::uint64_t boundary = 0; boundary < 20; ++boundary)
	{
		const auto mask = static_cast<std::uint16_t>((1 + boundary % 15) << 4);
		track.sample(boundary, pads{mask, 0});
	}
	static_assert(pbd::practice::history_size == 16, "the Practice HUD shows sixteen history rows");
	check(track.inputs()[0].count == pbd::practice::history_size && track.inputs()[1].count == 1, "bounded history must preserve each port's own edges");
	for (std::size_t row = 0; row < pbd::practice::history_size; ++row)
	{
		const auto mask = static_cast<std::uint16_t>((1 + (19 - row) % 15) << 4);
		check(
			track.inputs()[0].rows[row].mask == mask && track.inputs()[0].rows[row].frames == 1, "bounded history must retain newest sixteen changes in order");
	}
	check(track.inputs()[1].rows[0].frames == 20, "unchanged other port must retain held frames while first port changes");
}

PBD_TEST(PbdPracticeHistory, AWideMaskKeepsOnlyTheGameplayBits)
{
	pbd::practice::history_tracker wide;
	check(wide.sample(0, std::array<std::uint32_t, 2>{0x12080, 0x0040}) && wide.inputs()[0].rows[0].mask == 0x2080,
		"wide masks must retain only PS3 gameplay bits");
}

PBD_TEST(PbdPracticeHistory, TheArrowsAreTheDirectionsPushedOnTheScreen)
{
	using pads = std::array<std::uint16_t, 2>;
	constexpr std::uint16_t L = 0x8000, R = 0x2000, D = 0x4000, two = 0x0010;

	// Arrows are the screen directions as pushed: forward is Right for P1 on the left and Left for P2 on the right.
	pbd::practice::history_tracker track;
	check(track.sample(1, pads{R, L}) && track.inputs()[0].rows[0].mask == R && track.inputs()[1].rows[0].mask == L,
		"forward must show the direction pushed on each side");

	// Holding a direction through a cross-up stays one row: the stick did not move.
	check(track.sample(2, pads{R, L}) && track.inputs()[0].count == 1 && track.inputs()[0].rows[0].frames == 2,
		"a held direction must stay one row");

	// An f, n, d, d/f+2 motion on the 2P side: screen Left, neutral, Down, Down+Left+2 reads as pushed.
	track.reset();
	check(track.sample(30, pads{L, 0}) && track.sample(31, pads{0, 0}) && track.sample(32, pads{D, 0}) &&
			  track.sample(33, pads{D | L | two, 0}),
		"the motion's frames must be sampled");
	const auto& p1 = track.inputs()[0];
	check(p1.count == 4 && p1.rows[3].mask == L && p1.rows[2].mask == 0 && p1.rows[1].mask == D && p1.rows[0].mask == (D | L | two),
		"the motion on the 2P side must read Left, neutral, Down, Down+Left+2");
}
