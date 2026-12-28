#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_tick_witness.h"
#include "Emu/PBD/core/rollback/pbd_correction_window.h"

using pbd::rollback::correction_window;
using pbd::rollback::repeated_tick;
using pbd::test::check;

namespace
{
	correction_window aimed()
	{
		correction_window out;
		out.aim(130, 3, true);
		return out;
	}

	correction_window running()
	{
		auto out = aimed();
		out.start();
		return out;
	}

	correction_window closing()
	{
		auto out = running();
		out.finish_ticks();
		return out;
	}
} // namespace

PBD_TEST(PbdCorrectionWindow, AimingNamesTheTicksThatWillRunAgain)
{
	const auto window = aimed();
	check(window.ready() && !window.open() && window.all_known());
	check(window.at() == 130 && window.depth() == 3 && window.first() == 127);
	check(!window.contains(126) && window.contains(127) && window.contains(129) && !window.contains(130));
	check(!correction_window{}.contains(0), "a window that was never aimed holds a tick");
}

PBD_TEST(PbdCorrectionWindow, NoCorrectionStartsWhileTheTicksRunAgain)
{
	auto window = running();
	check(window.open() && !window.ready());
	check(!window.close(true) && window.open(), "a boundary inside the window ended it");
}

PBD_TEST(PbdCorrectionWindow, TheLastFrameStaysInTheWindowUntilTheNextBoundary)
{
	const auto window = closing();
	check(window.open() && !window.ready());
}

PBD_TEST(PbdCorrectionWindow, TheBoundaryAfterItEndsAWindowOnce)
{
	auto window = closing();
	check(window.close(true) && window.ready() && !window.open());
	check(!window.close(true) && window.ready());
	window.aim(131, 1, false);
	check(window.ready() && window.first() == 130 && !window.all_known());
}

PBD_TEST(PbdCorrectionWindow, AForcedCorrectionRunsOnce)
{
	auto window = closing();
	check(window.close(false) && !window.ready() && !window.open());
}

PBD_TEST(PbdCorrectionWindow, NothingFollowsAStop)
{
	for (auto window : {aimed(), running(), closing()})
	{
		window.stop();
		check(!window.ready() && !window.open() && !window.close(true) && !window.ready());
	}
}

PBD_TEST(PbdRepeatedTick, TheTicksOfAWindowFollowEachOther)
{
	repeated_tick tick;
	check(!tick.active());
	tick.begin(127);
	check(tick.active() && tick.index() == 127);
	tick.advance();
	check(tick.active() && tick.index() == 128);
	tick.end();
	check(!tick.active() && tick.index() == 128, "the last tick is still named once none runs again");
}

// Steps whose counters could not be read are caught up from the count itself. Only a count that the steps in between
// cannot have made is a wrong one.
PBD_TEST(PbdTickWitness, TheCountSaysWhatRanWhileItCouldNotBeRead)
{
	using pbd::tick_witness::after_unread;
	// One step unread: it and the step that reads again ran none, one or two battle frames.
	for (u32 ran = 0; ran <= 2; ++ran)
	{
		const auto caught = after_unread(100 + 7 + ran, 100, 7, 1);
		check(caught && caught->fight == (ran != 0) && caught->fight_count == 7 + ran);
	}
	check(!after_unread(110, 100, 7, 1) && !after_unread(106, 100, 7, 1));
	check(after_unread(110, 100, 7, 2)->fight_count == 10);
}
