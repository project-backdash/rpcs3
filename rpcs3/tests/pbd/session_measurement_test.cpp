#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_stall_metrics.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/session/pbd_ordinary_metrics.h"

#include <cstdlib>
#include <filesystem>

#if defined(_WIN32) && GTEST_HAS_DEATH_TEST
PBD_TEST(PbdSessionMeasurementDeathTest, APlayersSessionTimesNothing)
{
	// Both measurements are decided once per process: each exit test restarts this test in a fresh process before they are.
	const auto output = std::filesystem::temp_directory_path();
	struct setting
	{
		const wchar_t* measurement;
		int exit_code;
	};
	// Exit code 1: the stall-metrics trace runs. 2: the startup export runs, which a session never does.
	for (const auto& value : {setting{L"", 1}, setting{L"1", 1}, setting{L"0", 0}})
	{
		EXPECT_EXIT(
			{
				if (!pbd::env::set_wide("PBD_ORDINARY_OUTPUT", output.c_str()) || !pbd::env::set_wide("PBD_SESSION", L"1") ||
					!pbd::env::set_wide("PBD_MEASUREMENT", value.measurement))
					std::_Exit(3);
				std::_Exit((pbd::stall_metrics::requested() ? 1 : 0) | (pbd::ordinary_metrics::requested() ? 2 : 0));
			},
			::testing::ExitedWithCode(value.exit_code), "");
	}
}
#endif
