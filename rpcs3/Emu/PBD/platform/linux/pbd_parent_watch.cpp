#include "Emu/PBD/platform/linux/pbd_parent_watch.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/platform/pbd_window_contract.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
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
		thread = std::jthread([this](std::stop_token closing)
			{
				bool reported = false;
				const auto failed = [&](int error, bool transient)
				{
					if (!reported || !transient)
						std::fprintf(stderr, "game_parent_wait_failed %d\n", error);
					reported = true;
					if (transient)
						std::this_thread::sleep_for(std::chrono::milliseconds(100));
				};
				if (wait_for_parent_exit(parent.value, stop.value, ::poll, failed, closing))
					::_exit(2);
			});
		return true;
	}

	parent_watch::~parent_watch()
	{
		if (thread.joinable())
		{
			thread.request_stop();
			while (::eventfd_write(stop.value, 1) < 0 && errno == EINTR)
			{
			}
			thread.join();
		}
	}
} // namespace pbd
