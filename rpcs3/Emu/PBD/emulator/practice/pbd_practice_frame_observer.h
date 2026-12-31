#pragma once

// What Practice's frame data keeps between the move code's events of a tick.

#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"
#include "Emu/PBD/core/practice/pbd_practice_whiff.h"
#include "util/types.hpp"

#include <array>
#include <optional>

namespace pbd::practice::native
{
	// Contacts actually applied, before any preview of the next cancel.
	const frames::calculator& frame_contacts() noexcept;

	// A replay's keyframe keeps this state (frame_save).
	struct frame_state
	{
		pbd::practice::frames::whiff_tracker attacks;
		pbd::practice::frames::calculator calculator;
		u64 generation = 0;
		std::optional<u32> counter;
		struct terminal_window
		{
			u32 move = 0, start = 0, end = 0;
		};
		std::array<terminal_window, 2> windows{};
	};
} // namespace pbd::practice::native
