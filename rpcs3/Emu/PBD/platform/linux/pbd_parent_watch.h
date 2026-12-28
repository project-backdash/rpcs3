#pragma once

#include "Emu/PBD/platform/pbd_os_handle.h"
#include "Emu/PBD/platform/pbd_process_watch.h"

#include <thread>

namespace pbd
{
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
