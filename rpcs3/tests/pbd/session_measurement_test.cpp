#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_stall_metrics.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/session/pbd_ordinary_metrics.h"

#include <cstdlib>
#include <filesystem>

#if defined(_WIN32) && GTEST_HAS_DEATH_TEST
#ifdef PBD_DIAGNOSTIC_BUILD
#include "failing_allocations.h"
#include "guest_memory.h"
#include "test_ppu.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/emulator/display/pbd_present_identity.h"

PBD_TEST(PbdSessionMeasurementDeathTest, ScopesNeedNoHeapAndWrongCountersStopSampling)
{
	const auto output = std::filesystem::temp_directory_path();
	for (const bool aligned : {true, false})
	{
		EXPECT_EXIT(
			{
				if (!pbd::env::set_wide("PBD_SESSION", L"") || !pbd::env::set_wide("PBD_MEASUREMENT", L"1") ||
					!pbd::env::set_wide("PBD_ORDINARY_OUTPUT", output.c_str()) || !pbd::env::set_wide("PBD_ORDINARY_SCOPES", L"1") ||
					!pbd::env::set_wide("PBD_ORDINARY_FIRST_COUNTER", L"1967"))
					std::_Exit(3);
				const pbd::test::guest_memory memory({0x10080000, 0x104c0000});
				const auto cpu = pbd::test::make_ppu("measured", pbd::supported_game::main_ppu_id);
				pbd::supported_title::note_boot(&pbd::executables::retail);
				vm::write32(pbd::supported_game::scene_address, pbd::supported_game::scene::round_play);
				vm::write32(pbd::supported_game::subscene_address, pbd::supported_game::scene::nothing_pending);
				vm::write32(pbd::game_address::input_counter, aligned ? 1967 : 1966);
				if (!pbd::ordinary_metrics::requested())
					std::_Exit(4);
				{
					const pbd::test::failing_allocations fail;
					const pbd::ordinary_metrics::hle_scope outer(*cpu, "outer");
					const pbd::ordinary_metrics::hle_scope inner(*cpu, "inner");
				}
				std::_Exit(pbd::frame_presentation::input_counter.load() == (aligned ? 1967u : 0u) ? 0 : 1);
			},
			::testing::ExitedWithCode(0), "");
	}
}
#endif

PBD_TEST(PbdSessionMeasurementDeathTest, ASessionWithoutAStallQueueDoesNotExportOnThePpu)
{
	const auto output = std::filesystem::temp_directory_path();
	EXPECT_EXIT(
		{
			// Leave the trace unavailable for this generation, then give the startup exporter a valid directory.
			if (!pbd::env::set_wide("PBD_SESSION", L"1") || !pbd::env::set_wide("PBD_MEASUREMENT", L"1") ||
				!pbd::env::set_wide("PBD_ORDINARY_OUTPUT", L"") || pbd::stall_metrics::requested() ||
				!pbd::env::set_wide("PBD_ORDINARY_OUTPUT", output.c_str()))
				std::_Exit(3);
			std::_Exit((pbd::stall_metrics::requested() ? 1 : 0) | (pbd::ordinary_metrics::requested() ? 2 : 0));
		},
		::testing::ExitedWithCode(0), "");
}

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
