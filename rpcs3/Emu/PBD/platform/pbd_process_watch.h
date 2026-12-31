#pragma once

#include <cstdint>

#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <poll.h>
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
		// Resource pressure can interrupt the listener and the independent parent watch alike. The caller
		// supplies its backoff and checks shutdown even if poll cannot see the wake descriptor.
		template <typename Poll, typename Failure, typename Closing>
		static int poll_until(Poll attempt, Failure failed, Closing closing)
		{
			while (!closing())
			{
				const int result = attempt();
				if (result >= 0)
					return result;
				const int error = errno;
				if (error == EINTR)
					continue;
				const bool transient = error == ENOMEM || error == EAGAIN;
				failed(error, transient);
				if (!transient)
					break;
			}
			return -1;
		}
		// A pidfd signals exit and later reaping. Failure to observe the descriptor proves neither.
		static bool exit_event(short events) noexcept
		{
			return events & (POLLIN | POLLHUP);
		}
#endif
		process_watch() = default;
		process_watch(const process_watch&) = delete;
		process_watch& operator=(const process_watch&) = delete;
		~process_watch()
		{
			close();
		}

		bool open(std::uint32_t pid);
		bool ended() const;
		void close();
	};
} // namespace pbd
