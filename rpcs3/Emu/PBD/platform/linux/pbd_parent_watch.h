#pragma once

#include "Emu/PBD/platform/pbd_process_watch.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <climits>
#include <cstdlib>
#include <thread>
#include <sys/eventfd.h>

namespace pbd
{
	// Headless imports have no game window, but retain the same parent lifetime as managed games.
	class parent_watch
	{
		process_watch parent;
		struct event
		{
			int value = -1;
			~event()
			{
				if (value >= 0)
					::close(value);
			}
		} stop;
		std::jthread thread;

	public:
		bool open()
		{
			const char* requested = pbd::session_mode::game_host_text();
			if (!requested || !*requested)
				return true;
			QJsonParseError error{};
			const auto object = QJsonDocument::fromJson(QByteArray(requested), &error).object();
			const auto pid = object["pid"].toInteger();
			if (error.error != QJsonParseError::NoError || object["schema"] != "pbd-game-host-1" ||
				pid <= 0 || pid > INT_MAX || pid == ::getpid() || !parent.open(static_cast<std::uint32_t>(pid)))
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
		~parent_watch()
		{
			if (thread.joinable())
			{
				while (::eventfd_write(stop.value, 1) < 0 && errno == EINTR)
				{
				}
				thread.join();
			}
		}
	};
} // namespace pbd
