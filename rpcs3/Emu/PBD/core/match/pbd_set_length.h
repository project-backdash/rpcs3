#pragma once

#include <cstdint>

// How long a set and its games are. The launcher offers first to 1 up to first to 10.
namespace pbd::set_length
{
	inline constexpr std::uint32_t max_first_to = 10;
	// The last game of the longest set: 9-9, then the game that decides it.
	inline constexpr std::uint32_t max_games = 2 * max_first_to - 1;
	// Every game but the first is a rematch.
	inline constexpr std::uint32_t max_rematches = max_games - 1;
	inline constexpr std::uint32_t rounds_per_game = 3;
} // namespace pbd::set_length
