#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_takes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>

using pbd::test::check;

PBD_TEST(PbdPracticeTakes, TrimNeutralCutsOnlyTheNeutralEndsOfATake)
{
	using namespace pbd::practice::controls;
	const std::array<std::uint16_t, 9> original{0, 0, 0x4000, 0x4000, 0, 0x80, 0, 0, 0};
	const auto leading = leading_neutral_frames(original);
	const auto trailing = trailing_neutral_frames(original);
	const auto trimmed = playback_frames(original, leading, trailing, true);
	check(leading == 2 && trailing == 3 && trimmed.size() == 4, "Trim Neutral removes the contiguous neutral frames at both ends");
	check(trimmed[0] == 0x4000 && trimmed[1] == 0x4000 && trimmed[2] == 0 && trimmed[3] == 0x80,
		"crouch setup and the neutral between two inputs must survive; the take ends on its last input");
	check(trimmed.data() == original.data() + 2, "the trimmed range is a view of the kept take");
	const auto full = playback_frames(original, leading, trailing, false);
	check(full.data() == original.data() && full.size() == original.size(), "trim off must restore the identical original");
	check(playback_frames(original, leading, 0, true).size() == 7, "a take kept with no trailing count (the custom movement) keeps its trailing neutral");
	const std::array<std::uint16_t, 3> attack{0x80, 0, 0x10};
	check(leading_neutral_frames(attack) == 0 && trailing_neutral_frames(attack) == 0 &&
			  playback_frames(attack, 0, 0, true).data() == attack.data() && playback_frames(attack, 0, 0, true).size() == 3,
		"a take that starts and ends on an input plays whole");
	const std::array<std::uint16_t, 4> setup{0, 0x8000, 0x6000, 0x2080};
	check(leading_neutral_frames(setup) == 1 && playback_frames(setup, 1, 0, true)[0] == 0x8000, "charge and diagonal stance setup must remain");
	const std::array<std::uint16_t, 1800> neutral{};
	check(leading_neutral_frames(neutral) == 1800 && trailing_neutral_frames(neutral) == 1800 &&
			  playback_frames(neutral, 1800, 1800, true).empty(),
		"an all-neutral take is retained but has no trimmed playback");
	check(playback_frames(neutral, 1800, 1800, false).size() == 1800 && !has_input(playback_frames(neutral, 1800, 1800, false)),
		"an all-neutral original kept with trim off is still never an action");
	check(has_input(attack) && has_input(trimmed) && !has_input(std::span<const std::uint16_t>{}), "an action needs at least one input");
	check(playback_frames(attack, 1800, 0, true).empty() && playback_frames(attack, 0, 1800, true).empty() &&
			  playback_frames(attack, 2, 0, true).size() == 1 && playback_frames(attack, 2, 0, true)[0] == 0x10 &&
			  playback_frames(attack, 2, 2, true).empty(),
		"stale or oversized trim counts must stay inside the take");
	check(leading_neutral_frames(std::span<const std::uint16_t>{}) == 0 && trailing_neutral_frames(std::span<const std::uint16_t>{}) == 0 &&
			  playback_frames(std::span<const std::uint16_t>{}, 0, 0, true).empty(),
		"empty take must remain safe");
}

PBD_TEST(PbdPracticeTakes, TheSlotPercentagesAddUpToAHundred)
{
	using weights = std::array<unsigned, 8>;
	for (const auto& input :
		{weights{1, 1, 1, 1, 1, 1, 1, 1}, weights{1, 2, 3, 4, 5, 6, 7, 8}, weights{0, 1, 0, 10, 0, 3, 0, 2}, weights{10, 0, 0, 0, 0, 0, 0, 0}})
	{
		const auto result = pbd::practice::controls::percentages(input);
		check(std::accumulate(result.begin(), result.end(), 0u) == 100, "enabled slot percentages must sum to exactly 100");
		const auto total = std::accumulate(input.begin(), input.end(), 0u);
		for (std::size_t slot = 0; slot < input.size(); ++slot)
		{
			if (!input[slot])
				check(result[slot] == 0, "disabled or empty slot must have zero displayed weight");
			else
				check(result[slot] == input[slot] * 100 / total || result[slot] == input[slot] * 100 / total + 1,
					"rounding must stay within one percentage point");
		}
	}
	check(pbd::practice::controls::percentages(weights{}) == weights{}, "no enabled slots must display all zero percentages");
	check(pbd::practice::controls::percentages(weights{1, 1, 1, 0, 0, 0, 0, 0}) == weights{34, 33, 33, 0, 0, 0, 0, 0},
		"equal fractional weights must round predictably without activating disabled slots");
}

PBD_TEST(PbdPracticeTakes, ARecordedSlotWithAFrequencyCanBePlayed)
{
	using weights = std::array<unsigned, 8>;
	using pbd::practice::controls::playback_available;
	check(!playback_available(weights{}), "with no recording there is nothing to play");
	weights filled{0, 0, 4, 0, 0, 0, 0, 1};
	check(playback_available(filled), "any recorded slot with a frequency can be played");
	filled[2] = 0;
	check(playback_available(filled), "the last slot alone is enough");
	filled[7] = 0;
	check(!playback_available(filled), "setting every recorded slot to Frequency 0 removes playback at once");
}
