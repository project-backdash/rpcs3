#include "pbd_test.h"
#include "rpcs3qt/pbd_game_window_lifetime.h"

PBD_TEST(PbdGameWindowLifetime, RepeatedCloseKeepsWindowUntilRendererHasStopped)
{
	using pbd::test::check;
	check(!pbd::game_window::can_destroy(system_state::running));
	check(!pbd::game_window::can_destroy(system_state::stopping),
		"a second close during teardown must leave the renderer's window alive");
	check(pbd::game_window::can_destroy(system_state::stopped),
		"the window may be released after teardown has finished");
}

PBD_TEST(PbdGameWindowLifetime, BootAndPausedStatesStillKeepTheWindow)
{
	for (const auto state : {system_state::loading, system_state::ready, system_state::starting,
			 system_state::paused, system_state::frozen})
	{
		pbd::test::check(!pbd::game_window::can_destroy(state));
	}
}
