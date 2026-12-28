#pragma once

#include <cstdint>

// Sizes the dummy's recordings share with their saved files, the menu and the lessons.
namespace pbd::practice
{
	// The Dummy Action slots of one dummy.
	inline constexpr std::uint32_t slot_count = 8;
	// The longest take: one word a frame for half a minute.
	inline constexpr std::uint32_t max_take_words = 1800;
} // namespace pbd::practice
