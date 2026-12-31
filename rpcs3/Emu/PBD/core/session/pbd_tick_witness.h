#pragma once

#include "Emu/PBD/core/util/pbd_types.h"

#include <optional>

namespace pbd::tick_witness
{
	struct caught_up
	{
		bool fight;
		u32 fight_count;
	};

	// caught_up::fight means at least one step in the gap fought. It does not identify the last step.
	// The first step whose counters are read again after `unread` steps without them: each of those steps and this one may
	// have run one battle frame, and the battle's count of used inputs says how many did. None for a count that moved in
	// any other way.
	constexpr std::optional<caught_up> after_unread(u32 inputs_used, u32 first_value, u32 fight_count, u32 unread) noexcept
	{
		const u32 ran = inputs_used - first_value - fight_count;
		if (ran > unread + 1)
			return std::nullopt;
		return caught_up{ran != 0, fight_count + ran};
	}
} // namespace pbd::tick_witness
