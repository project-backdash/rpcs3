// Modified by Project Backdash, 2026-12-10 to 2026-12-28.
#include "util/logs.hpp"
#include <gtest/gtest.h>
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/util/pbd_env.h"

int main(int argc, char** argv)
{
	::testing::InitGoogleTest(&argc, argv);
	// Its purpose is read once, from the launch settings, so no test's own settings may be the first it sees. A held
	// match test runs again in a new process, where its own settings are the ones to read.
	if (pbd::env::path("PBD_TEST_HELD_MATCH").empty())
		pbd::held_presentation::output();

	const int result = RUN_ALL_TESTS();
	// Detach registered listeners before their static owners are destroyed.
	logs::listener::shutdown_all();
	return result;
}
