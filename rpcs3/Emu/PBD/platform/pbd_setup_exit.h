#pragma once

#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#endif

namespace pbd::platform
{
	[[noreturn]] inline void exit_failed_setup(int status) noexcept
	{
#ifdef _WIN32
		// Setup has flushed its diagnostics. DLL teardown after a device refusal can
		// hang the child while the launcher waits for its process handle.
		::TerminateProcess(::GetCurrentProcess(), static_cast<UINT>(status));
#endif
		std::_Exit(status);
	}
} // namespace pbd::platform
