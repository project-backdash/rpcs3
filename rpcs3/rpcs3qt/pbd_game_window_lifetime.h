#pragma once

#include "Emu/System.h"

namespace pbd::game_window
{
	// The renderer keeps its window through teardown, including any queued main-thread work.
	constexpr bool can_destroy(system_state state)
	{
		return state == system_state::stopped;
	}
} // namespace pbd::game_window
