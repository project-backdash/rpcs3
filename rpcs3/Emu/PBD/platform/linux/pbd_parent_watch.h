#pragma once

#include "Emu/PBD/platform/pbd_os_handle.h"
#include "Emu/PBD/platform/pbd_process_watch.h"

#include <cerrno>
#include <stop_token>
#include <thread>

namespace pbd
{
	// Only an exit reported by the pidfd may end the game. Stop listening on a broken descriptor.
	template <typename Poll, typename Failure>
	bool wait_for_parent_exit(int parent, int stop, Poll poll_wait, Failure failed, std::stop_token closing)
	{
		// A persistently failing poll cannot see the eventfd that wakes a healthy wait at shutdown.
		while (!closing.stop_requested())
		{
			pollfd waits[]{{parent, POLLIN, 0}, {stop, POLLIN, 0}};
			const int result = process_watch::poll_until([&]
				{
					return poll_wait(waits, 2, -1);
				},
				failed, [&]
				{
					return closing.stop_requested();
				});
			if (result < 0)
				return false;
			if (waits[1].revents & POLLIN)
				return false;
			if (process_watch::exit_event(waits[0].revents))
				return true;
			if (waits[0].revents || waits[1].revents)
			{
				failed(EBADF, false);
				return false;
			}
		}
		return false;
	}

	// Headless imports have no game window, but retain the same parent lifetime as managed games.
	class parent_watch
	{
		process_watch parent;
		os_handle stop;
		std::jthread thread;

	public:
		~parent_watch();
		// Ends this process with the launcher that the window contract names. False when that launcher cannot be watched; true
		// without a contract.
		bool open();
	};
} // namespace pbd
