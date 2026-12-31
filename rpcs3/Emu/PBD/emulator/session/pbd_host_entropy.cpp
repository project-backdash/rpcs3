#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_host_entropy.h"

#include <chrono>
#include <exception>
#include <random>

namespace pbd::session_runtime
{
	u32 host_random_word() noexcept
	{
		return host_random_word([]() -> u32 { return std::random_device{}(); },
			[]() -> u64 { return static_cast<u64>(std::chrono::high_resolution_clock::now().time_since_epoch().count()); });
	}

	u32 host_random_word(u32 (*draw)(), u64 (*clock_ticks)()) noexcept
	{
		try
		{
			return draw();
		}
		catch (const std::exception&)
		{
			// No entropy source on this system: the clock still differs from run to run.
			const auto ticks = clock_ticks();
			return static_cast<u32>(ticks ^ (ticks >> 32));
		}
	}
} // namespace pbd::session_runtime
