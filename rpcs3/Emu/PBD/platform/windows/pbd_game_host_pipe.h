#pragma once

// The named pipe on which the launcher commands the game window.

#include "Emu/PBD/platform/pbd_os_handle.h"
#include "Emu/PBD/platform/windows/pbd_game_host_platform.h"

#ifdef _WIN32
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include <windows.h>

namespace pbd::game_host
{
	// Each connection carries one short request and its answer (docs/design/game-hosting.md).
	class control_pipe
	{
	public:
		// What ends or interrupts a wait on the pipe. The window owns the handles.
		struct wake_events
		{
			HANDLE stop = nullptr;            // the game is closing
			HANDLE launcher = nullptr;        // the launcher's process
			HANDLE monitor_changed = nullptr; // the game may be on another monitor
		};

		// `monitor_changed` runs on the thread of serve(). False when the pipe could not be made.
		bool open(const wake_events& wait_for, std::function<void()> monitor_changed,
			decltype(&CreateEventW) create_event = CreateEventW);
		// Passes each request to `answer` until the game closes. Ends the process when the launcher's has ended.
		void serve(const std::function<std::string_view(std::string_view)>& answer);

	private:
		os_handle m_pipe, m_done;
		wake_events m_events;
		std::function<void()> m_monitor_changed;
		bool m_error_logged = false;

		bool wait(HANDLE event, DWORD timeout);
		bool completed(OVERLAPPED& operation, DWORD timeout);
		bool connect(OVERLAPPED& operation);
		bool read_message(OVERLAPPED& operation, std::string& message);
		bool write_message(OVERLAPPED& operation, std::string_view message);
	};
} // namespace pbd::game_host
#endif
