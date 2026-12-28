// The launcher ends an emulator it started with SIGTERM. Starting SDL for controllers must keep the default action for it:
// an SDL handler turns the signal into a quit event, which the emulator never reads, so it would keep running.
#include "pbd_test.h"

#include "stdafx.h"
#include "Emu/emu_callbacks.h"
#include "Input/sdl_instance.h"

#include <csignal>
#include <functional>

#ifdef HAVE_SDL3

using pbd::test::check;

PBD_TEST(PbdSdlInstance, KeepsTheDefaultTerminationAction)
{
	struct sigaction action{};
	check(sigaction(SIGTERM, nullptr, &action) == 0 && action.sa_handler == SIG_DFL,
		"the test process did not start with the default SIGTERM action");
	struct restore
	{
		decltype(g_emu_callbacks.call_from_main_thread) saved = g_emu_callbacks.call_from_main_thread;
		~restore()
		{
			g_emu_callbacks.call_from_main_thread = saved;
		}
	} restored;
	g_emu_callbacks.call_from_main_thread = [](std::function<void()> call, atomic_t<u32>* done)
	{
		call();
		if (done)
			*done = 1;
	};
	check(sdl_instance::get_instance().initialize(), "SDL did not start");
	check(sigaction(SIGTERM, nullptr, &action) == 0 && action.sa_handler == SIG_DFL,
		"starting SDL replaced the default SIGTERM action");
}

#endif
