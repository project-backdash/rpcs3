#include "pbd_test.h"

#include "Emu/PBD/emulator/display/pbd_present_pacing.h"
#include "Emu/PBD/core/display/pbd_display_rate.h"

#include <array>
#include <cstdint>

using pbd::test::check;

PBD_TEST(PbdPresentPacing, FramesLeaveOnASteadyGridThatFollowsThem)
{
	using pbd::present_pacing::cadence;
	cadence rhythm;
	constexpr std::uint32_t period = 16'683;
	constexpr std::uint64_t far = ~std::uint64_t{0} / 2;
	const std::array<std::uint64_t, 4> jitter{0, 3'000, 1'000, 2'000};
	std::uint64_t base = 10'000'000, shown = 0, previous = 0;
	for (unsigned frame = 0; frame < 120; ++frame, base += period)
	{
		const std::uint64_t ready = base + jitter[frame % jitter.size()];
		shown = rhythm.target(ready, far, period);
		check(shown >= ready, "a frame never leaves before it is ready");
		if (frame >= 8)
			check(shown - previous == period, "frames that vary by 3 ms still leave exactly one period apart");
		previous = shown;
	}
	check(shown - (base - period) <= 3'000 + cadence::margin_us + 1'000, "the grid sits just after the slowest recent frames");

	const std::uint64_t late = base + 9'000;
	check(rhythm.target(late, far, period) == late, "a frame that missed its slot leaves at once");
	base += period;
	check(rhythm.target(base, base + 500, period) == base + 500, "and none is held past the latest time it may leave");

	base += 50 * period;
	const std::uint64_t after_pause = rhythm.target(base, far, period);
	check(after_pause == base + cadence::margin_us, "after a pause the rhythm starts again at the next frame");
}

namespace
{
	// The game that is running, while this lives.
	struct running_game
	{
		const bool supported = pbd::supported_title::running();
		explicit running_game(std::string_view title)
		{
			pbd::supported_title::note_boot(title);
		}
		~running_game()
		{
			pbd::supported_title::note_boot(supported ? pbd::supported_game::title_id : "");
		}
	};
} // namespace

PBD_TEST(PbdPresentPacing, DisplayLimitNeverRunsBelowTheGame)
{
	const running_game game(pbd::supported_game::title_id);
	for (const double refresh : {0., 1., 20., 23.976, 24., 29.97, 30., 48., 50., 59., 59.94, 60.})
	{
		const double limit = pbd::display_rate::frame_limit(refresh);
		check(limit == 60., "a slow or unknown display keeps the game's 60 fps limit");
		check(static_cast<std::uint64_t>(1'000'000 / limit) == 16'666, "the flip limiter cannot add a longer frame period");
	}
}

PBD_TEST(PbdPresentPacing, DisplayLimitOfAnotherGameIsTheDisplaysRate)
{
	const running_game game("BLES00000");
	for (const double refresh : {20., 50., 59.94, 144.})
		check(pbd::display_rate::frame_limit(refresh) == refresh);
}

PBD_TEST(PbdPresentPacing, DisplayLimitKeepsFasterRefreshRates)
{
	const running_game game(pbd::supported_game::title_id);
	for (const double refresh : {60.001, 72., 90., 119.88, 120., 144., 165., 240.})
	{
		const double limit = pbd::display_rate::frame_limit(refresh);
		check(limit == refresh, "a faster display keeps its existing cap ahead of early present and grid pacing");
		check(static_cast<std::uint64_t>(1'000'000 / limit) <= 16'666);
	}
}
