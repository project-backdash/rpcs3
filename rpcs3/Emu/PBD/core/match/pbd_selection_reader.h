#pragma once

#include "Emu/PBD/core/match/pbd_select_steering.h"

#include <array>
#include <optional>

namespace pbd::hidden_selection
{
	// Steering, the timer and the costume panel read the same select during one local input sample.
	// Only a verified observation can serve another reader. No guest pointers survive the sample.
	template <typename Reader>
	class observation_pass
	{
		std::array<std::optional<observation>, 2> sides{};

	public:
		template <typename Read = Reader>
		const observation* get(u32 role, Read&& read = Reader{})
		{
			if (role >= sides.size())
				return nullptr;
			auto& seen = sides[role];
			if (!seen || !seen->verified)
				seen = read(role);
			return seen && seen->verified ? &*seen : nullptr;
		}
	};
} // namespace pbd::hidden_selection
