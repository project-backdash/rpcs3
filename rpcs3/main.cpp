// Modified by Project Backdash, 2026-12-10.
#include "stdafx.h"
#include "rpcs3.h"
#include "pbd-build-family.h"
#ifdef __linux__
#include "Emu/PBD/platform/linux/pbd_parent_watch.h"
#endif

LOG_CHANNEL(sys_log, "SYS");

int main(int argc, char** argv)
{
	sys_log.notice("Native build identity: %s", PBD_NATIVE_BUILD_MARKER);
#ifdef __linux__
	pbd::parent_watch parent;
	if (!parent.open())
	{
		std::fputs("game_parent_watch_failed\n", stderr);
		return 2;
	}
#endif
	const int exit_code = run_rpcs3(argc, argv);
	sys_log.notice("RPCS3 terminated with exit code %d", exit_code);
	return exit_code;
}
