#include "Emu/PBD/platform/pbd_process_watch.h"

#ifdef __linux__
#include <climits>
#include <poll.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace pbd
{
	bool process_watch::open(std::uint32_t pid)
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

	bool process_watch::ended() const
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

	void process_watch::close()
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
} // namespace pbd
