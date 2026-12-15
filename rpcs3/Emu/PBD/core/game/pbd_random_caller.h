#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace pbd::random_caller
{
	// A draw from inside an MT wrapper reports the wrapper's caller, read from its linkage area.
	// read(address, value) supplies a host-order integer and returns false for unreadable memory.
	template <typename Read>
	std::uint32_t mt_caller(std::uint32_t lr, std::uint32_t sp, Read&& read)
	{
		const auto inside = [lr](const pbd::supported_game::address_span& code)
		{
			return lr >= code.begin && lr < code.end;
		};
		if (std::none_of(pbd::supported_game::mt_wrappers.begin(), pbd::supported_game::mt_wrappers.end(), inside))
			return lr;
		// PPU linkage slots are eight bytes, even when guest addresses fit in 32 bits.
		std::uint64_t back = 0;
		std::uint64_t saved = 0;
		if (sp > std::numeric_limits<std::uint32_t>::max() - sizeof(back) + 1 || !read(sp, back) || !back ||
			back > std::numeric_limits<std::uint32_t>::max() - 0x17 ||
			!read(static_cast<std::uint32_t>(back) + 0x10, saved))
			return lr;
		return static_cast<std::uint32_t>(saved);
	}
} // namespace pbd::random_caller
