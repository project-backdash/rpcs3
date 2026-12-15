#pragma once

#include <cstdint>

#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <climits>
#include <poll.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace pbd
{
	// A process exit is independent of GUI responsiveness. Linux pins its identity with a pidfd.
	class process_watch
	{
	public:
#ifdef _WIN32
		HANDLE value = nullptr;
#elif defined(__linux__)
		int value = -1;
#endif
		process_watch() = default;
		process_watch(const process_watch&) = delete;
		process_watch& operator=(const process_watch&) = delete;
		~process_watch()
		{
			close();
		}

		bool open(std::uint32_t pid)
		{
#ifdef _WIN32
			value = OpenProcess(SYNCHRONIZE, FALSE, pid);
			return value != nullptr;
#elif defined(__linux__)
			if (!pid || pid > INT_MAX)
				return false;
#ifdef SYS_pidfd_open
			value = static_cast<int>(::syscall(SYS_pidfd_open, static_cast<pid_t>(pid), 0));
			return value >= 0;
#else
			return false;
#endif
#else
			(void)pid;
			return false;
#endif
		}

		bool ended() const
		{
#ifdef _WIN32
			return WaitForSingleObject(value, 0) != WAIT_TIMEOUT;
#elif defined(__linux__)
			if (value >= 0)
			{
				pollfd watch{value, POLLIN, 0};
				return ::poll(&watch, 1, 0) > 0 && (watch.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL));
			}
			return true;
#else
			return true;
#endif
		}

		void close()
		{
#ifdef _WIN32
			if (value)
				CloseHandle(value);
			value = nullptr;
#elif defined(__linux__)
			if (value >= 0)
				::close(value);
			value = -1;
#endif
		}
	};
} // namespace pbd
