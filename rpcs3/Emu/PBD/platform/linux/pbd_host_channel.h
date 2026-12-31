#pragma once

// The Unix socket on which the launcher commands the game window.

#include "Emu/PBD/platform/pbd_os_handle.h"
#include "Emu/PBD/platform/pbd_process_watch.h"

#include <atomic>
#include <cerrno>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

namespace pbd::game_host
{
	inline std::string_view linux_visibility_response(bool frame, bool shown, bool front, bool minimized)
	{
		if (minimized)
			return frame ? "NO READY MIN\n" : "NO MINIMIZED\n";
		if (frame && !(shown && front))
			return front ? "NO READY FRONT\n" : "NO READY\n";
		return frame && shown && front ? "OK\n" : front ? "NO FRONT\n" :
		                                                  "NO\n";
	}

	// A resource error leaves the connection queued. An immediate poll would still see it.
	template <class Accept, class Pause>
	int accept_connection(Accept accept, Pause pause)
	{
		const int fd = accept();
		if (fd < 0 && errno != ECONNABORTED && errno != EAGAIN && errno != EINTR)
			pause(1000);
		return fd;
	}

	// Reserve a slot for Close at startup. Only the channel thread arms it or confirms a reply.
	class close_request
	{
		bool armed = false;
		std::atomic<bool> pending{false};

	public:
		void begin(bool close)
		{
			armed = close;
		}
		void acknowledge(auto wake)
		{
			if (armed)
			{
				armed = false;
				pending.store(true);
				wake();
			}
		}
		bool take()
		{
			return pending.exchange(false);
		}
	};

	// Each connection carries one short request and its answer (docs/design/game-hosting.md).
	class channel
	{
	public:
		~channel();
		// `name`: the socket's path, in a folder that only this user can open. False when the socket could not be made.
		bool open(std::uint32_t launcher_pid, const std::string& name);
		// Wakes run(), which then returns.
		void stop();
		// Answers one launcher request at a time: `request` turns the message into the reply, and `acknowledged` runs once the
		// launcher confirmed that reply.
		void run(std::stop_token stop, const std::function<std::string_view(std::string_view)>& request, const std::function<void()>& acknowledged);

	private:
		os_handle listener, stop_event;
		std::atomic<bool> stopping{false};
		std::string path;
		pbd::process_watch launcher;

		bool wait(int fd, short events, int timeout);
		bool read_message(int fd, std::string& message);
		bool write_message(int fd, std::string_view message);
	};
} // namespace pbd::game_host
