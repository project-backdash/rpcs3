#pragma once

#include "util/types.hpp"

namespace pbd::session_runtime
{
	struct practice_pause_observation
	{
		bool valid = false, paused = true;
		u32 menu = 0, counter = 0;
	};

	// The game's own pause state, read from guest memory.
	practice_pause_observation read_practice_pause() noexcept;
} // namespace pbd::session_runtime
