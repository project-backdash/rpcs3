#pragma once

// What Practice's frame data keeps between the move code's events of a tick, and the events themselves.

#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"
#include "Emu/PBD/core/practice/pbd_practice_reference.h"
#include "Emu/PBD/core/practice/pbd_practice_whiff.h"
#include "util/types.hpp"

#include <array>
#include <optional>

namespace pbd::practice::native
{
	// A replay's keyframe keeps this part (frame_save).
	struct frame_state
	{
		pbd::practice::frames::whiff_tracker attacks;
		pbd::practice::frames::calculator calculator;
		std::array<pbd::practice::reference::result, 2> references;
		u64 generation = 0;
		std::optional<u32> counter;
		struct terminal_window
		{
			u32 move = 0, start = 0, end = 0;
		};
		std::array<terminal_window, 2> windows{};
	};
	struct frame_observer : frame_state
	{
		std::array<pbd::practice::frames::event, 64> observations{};
		u32 observation_count = 0;
		void observe(u32 pc, unsigned side, u32 flags = 0, u32 first = 0, u32 last = 0, u32 target = 0);
	};
} // namespace pbd::practice::native
