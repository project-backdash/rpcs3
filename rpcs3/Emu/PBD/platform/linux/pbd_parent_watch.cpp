#include "Emu/PBD/platform/linux/pbd_parent_watch.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/platform/pbd_window_contract.h"

#include <cerrno>
#include <cstdint>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace pbd
{
	bool parent_watch::open()
	{
		const char* text = pbd::session_mode::game_host_text();
		if (!text || !*text)
			return true;
		const auto contract = game_host::parse_window_contract(text, static_cast<std::uint32_t>(::getpid()));
		if (!contract || !parent.open(contract->launcher_pid))
			return false;
		stop.value = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
		if (stop.value < 0)
			return false;
		thread = std::jthread([this]
			{
				for (;;)
				{
					if (parent.ended())
						::_exit(2);
					pollfd waits[]{{parent.value, POLLIN, 0}, {stop.value, POLLIN, 0}};
					const int result = ::poll(waits, 2, -1);
					if (result > 0 && waits[1].revents)
						return;
					if (result < 0 && errno != EINTR)
						::_exit(2);
				}
			});
		return true;
	}

	parent_watch::~parent_watch()
	{
		if (thread.joinable())
		{
			while (::eventfd_write(stop.value, 1) < 0 && errno == EINTR)
			{
			}
			thread.join();
		}
	}
} // namespace pbd
