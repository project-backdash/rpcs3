#pragma once

// The launcher's window contract, with its window found and checked.

#include "Emu/PBD/platform/windows/pbd_game_host_shell.h"

#ifdef _WIN32
#include <windows.h>

namespace pbd::game_host
{
	// Without a request there is no parent.
	struct launcher_request
	{
		HWND parent = nullptr;
		DWORD launcher_pid = 0;
		WPARAM token = 0;
		window_mode mode = window_mode::in_launcher;
		bool hosted = false; // the launcher shows the game; otherwise the game keeps a window of its own
		bool painted_return = false;
		bool force_hidden = false;
	};

	// Throws the words for the player when the contract cannot be used.
	launcher_request read_launcher_request();
} // namespace pbd::game_host
#endif
