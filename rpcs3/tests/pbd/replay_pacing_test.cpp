#include "pbd_test.h"

#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Emu/PBD/emulator/session/pbd_host_pace.h"

using pbd::test::check;

PBD_TEST(PbdReplayPacing, AWatchTakesExactWithholdAndGivesItBack)
{
	pbd::replay_pacing::channel pacing;
	pacing.exact.store(1);
	const u32 saved = pacing.suspend_exact_withhold();
	check(saved == 1 && pacing.exact.load() == 0);
	pacing.resume_exact_withhold(saved);
	check(pacing.exact.load() == 1);
}

PBD_TEST(PbdReplayPacing, ThePlayersRateComesBackThroughNestedPaces)
{
	namespace pace = pbd::host_pace;
	struct restore_rate
	{
		u32 rate = pace::current();
		~restore_rate()
		{
			g_cfg.video.vblank_rate.set(rate);
		}
	} restore;
	g_cfg.video.vblank_rate.set(75);
	pbd::replay_pacing::channel pacing;
	pace::put_back(pacing);
	check(pace::current() == 75 && pace::player(pacing) == 75 && !pacing.vblank_request.load(), "nothing was put back, yet a rate was asked for");
	// A fast forward, a load inside it, and the load's end back to the fast forward.
	pace::run_at(pacing, 240);
	pace::run_at(pacing, 600);
	check(pace::current() == 600 && pacing.vblank_request.load() == 600 && pace::player(pacing) == 75);
	pace::run_at(pacing, 240);
	check(pace::current() == 240 && pace::player(pacing) == 75);
	pace::put_back(pacing);
	check(pace::current() == 75 && pacing.vblank_request.load() == 75);
	// Back at the player's rate, a rate the player sets later is the one kept.
	g_cfg.video.vblank_rate.set(60);
	pace::run_at(pacing, 120);
	pace::put_back(pacing);
	check(pace::current() == 60);
}

PBD_TEST(PbdReplayPacing, AWatcherDrawsACatchUpOnScreenAtTheLivePace)
{
	constexpr u64 period = 16'666; // microseconds: the live game's 60 Hz
	pbd::replay_pacing::watcher_draws draws;
	check(!draws.skip(true, false, 1'000'000, period), "the first frame of a catch-up on screen is drawn");
	check(draws.skip(true, false, 1'002'000, period) && draws.skip(true, false, 1'016'665, period),
		"the frames inside the live frame period skip the scene's draw calls");
	check(!draws.skip(true, false, 1'017'000, period), "the first frame of the next live frame period is drawn");
	check(draws.skip(true, false, 1'033'000, period) && !draws.skip(true, false, 1'033'332, period),
		"drawn frames keep the live frame grid");
	check(!draws.skip(true, false, 1'100'000, period) && draws.skip(true, false, 1'110'000, period) &&
			  !draws.skip(true, false, 1'116'666, period),
		"a frame a period or more late is drawn and starts the grid again");
	check(draws.skip(true, true, 1'120'000, period) && draws.skip(true, true, 1'140'000, period),
		"a catch-up under the cover skips every frame's draw calls");
	check(!draws.skip(true, false, 1'141'000, period), "a catch-up that leaves the cover draws its next frame");
	check(!draws.skip(false, false, 1'142'000, period) && !draws.skip(false, true, 1'143'000, period),
		"the live pace keeps the watch's own draw setting");
}
