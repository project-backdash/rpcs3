#include "stdafx.h"
#include "Emu/PBD/core/util/pbd_host.h"

#include <chrono>

#ifdef _WIN32
#include <windows.h>
#include <Psapi.h>
#include <TlHelp32.h>
#endif

namespace pbd::host::metrics
{
	std::uint64_t counter() noexcept
	{
#ifdef _WIN32
		LARGE_INTEGER value{};
		QueryPerformanceCounter(&value);
		return value.QuadPart;
#else
		return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
	}
	std::uint64_t frequency() noexcept
	{
#ifdef _WIN32
		LARGE_INTEGER value{};
		QueryPerformanceFrequency(&value);
		return value.QuadPart;
#else
		using tick = std::chrono::steady_clock::period;
		return static_cast<std::uint64_t>(tick::den / tick::num);
#endif
	}
	std::uint32_t current_thread_id() noexcept
	{
#ifdef _WIN32
		return GetCurrentThreadId();
#else
		return 0;
#endif
	}
	bool thread_cycles(std::uint64_t& value) noexcept
	{
		value = 0;
#ifdef _WIN32
		return QueryThreadCycleTime(GetCurrentThread(), &value) != 0;
#else
		return false;
#endif
	}
	thread_usage thread_times() noexcept
	{
		thread_usage value;
#ifdef _WIN32
		FILETIME created{}, exited{}, kernel{}, user{};
		value.valid = GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user) &&
		              QueryThreadCycleTime(GetCurrentThread(), &value.cycles);
		value.kernel = (std::uint64_t{kernel.dwHighDateTime} << 32) | kernel.dwLowDateTime;
		value.user = (std::uint64_t{user.dwHighDateTime} << 32) | user.dwLowDateTime;
#endif
		return value;
	}
	memory_usage process_memory() noexcept
	{
		memory_usage value;
#ifdef _WIN32
		PROCESS_MEMORY_COUNTERS_EX memory{};
		memory.cb = sizeof(memory);
		value.valid = K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)) != 0;
		value.private_bytes = memory.PrivateUsage;
		value.working_bytes = memory.WorkingSetSize;
		value.page_faults = memory.PageFaultCount;
		value.peak_working_bytes = memory.PeakWorkingSetSize;
#endif
		return value;
	}
	bool process_handles(std::uint32_t& value) noexcept
	{
		value = 0;
#ifdef _WIN32
		DWORD handles = 0;
		const bool valid = GetProcessHandleCount(GetCurrentProcess(), &handles) != 0;
		value = handles;
		return valid;
#else
		return false;
#endif
	}
	bool process_threads(std::uint32_t& value) noexcept
	{
		value = 0;
#ifdef _WIN32
		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
		if (snapshot == INVALID_HANDLE_VALUE)
			return false;
		THREADENTRY32 thread{};
		thread.dwSize = sizeof(thread);
		for (BOOL found = Thread32First(snapshot, &thread); found; found = Thread32Next(snapshot, &thread))
			value += thread.th32OwnerProcessID == GetCurrentProcessId();
		// Any other error leaves a count of some of the threads.
		const bool counted = GetLastError() == ERROR_NO_MORE_FILES;
		CloseHandle(snapshot);
		return counted;
#else
		return false;
#endif
	}
} // namespace pbd::host::metrics
