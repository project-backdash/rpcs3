#pragma once

#include "Emu/PBD/core/match/pbd_select_steering.h"

#include <algorithm>
#include <numeric>

// The select's tables, in the shape pbd::hidden_selection::read_native_tables returns, for tests that steer it.
namespace pbd::test
{
	inline pbd::hidden_selection::tables select_tables()
	{
		using namespace pbd::hidden_selection;
		tables value;
		// Synthetic grid. Keep the cursor and wraparound cases used by the steering tests,
		// then fill the other cells in ascending order.
		constexpr u16 characters[]{
			0, 1, 2, 3, 4, 31, 32, 6, 7, 8, 9, 10,
			13, 14, 5, 15, 16, 17, 18, 19, 20, 21, 12, 11,
			35, 22, 23, 25, 26, 27, 24, 28, 29, 33, 30, 34};
		for (u32 i = 0; i < 36; ++i)
		{
			value.grid[i].character = characters[i];
			value.grid[i].neighbor = {static_cast<std::uint8_t>((i + 24) % 36), static_cast<std::uint8_t>((i + 12) % 36),
				static_cast<std::uint8_t>((i / 12) * 12 + (i + 11) % 12), static_cast<std::uint8_t>((i / 12) * 12 + (i + 1) % 12)};
		}
		// Assign consecutive rows. Vary the group sizes while keeping the fighters used
		// by the cursor, custom slot and locked boss tests at their expected row numbers.
		constexpr auto counts = []
		{
			std::array<u16, 35> sizes{};
			sizes.fill(2);
			for (auto id : {0u, 3u, 8u, 9u, 10u, 12u, 15u, 18u, 34u})
				sizes[id] = 3;
			sizes[7] = 5;
			sizes[24] = 4;
			return sizes;
		}();
		static_assert(std::accumulate(counts.begin(), counts.end(), 0u) + 1 == std::tuple_size_v<decltype(value.characters)>);
		// Put fighter 33 before 30 so the custom slot examples still use rows 77 and 78.
		std::array<u16, counts.size()> order{};
		std::iota(order.begin(), order.end(), 0);
		std::rotate(order.begin() + 30, order.begin() + 33, order.begin() + 34);
		u32 next = 0;
		for (const u16 character : order)
		{
			for (u16 variant = 0; variant < counts[character]; ++variant)
			{
				value.costumes[character].rows.push_back(next);
				value.characters.at(next++) = {character, variant};
			}
		}
		value.characters.at(next) = {34, 3}; // Unavailable variant.
		// Start with each button selecting its own index. Exercise alternate buttons
		// for the two- and five-variant groups.
		for (u32 i = 0; i < value.buttons.size(); ++i)
			value.buttons[i] = static_cast<std::uint8_t>(i % confirms.size());
		std::swap(value.buttons[1], value.buttons[2]);
		std::swap(value.buttons[21], value.buttons[22]);
		std::swap(value.buttons[23], value.buttons[24]);
		value.availability = 0x7ffffffffull;
		value.verified = true;
		return value;
	}
} // namespace pbd::test
