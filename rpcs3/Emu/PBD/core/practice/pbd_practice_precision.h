#pragma once

#include "Emu/PBD/core/practice/pbd_movement_observation.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

namespace pbd::practice::precision
{
	using u32 = std::uint32_t;
	using u16 = std::uint16_t;
	using pad_bits::directions;
	inline constexpr u16 attacks = pad_bits::face, two = pad_bits::triangle, four = pad_bits::circle;
	inline constexpr u32 capacity = 96, step_limit = 16, commit_limit = 8;
	struct input
	{
		u16 word = 0;
		u32 frames = 0;
	};
	struct attempt
	{
		std::array<input, 8> inputs{};
		u32 count = 0, first = 0, pressed = 0;
		u16 button = 0;
		bool shortcut = false;
	};
	struct performed
	{
		u32 allocation = 0, cursor = 0, startup = 0;
		std::string name;
	};
	struct result
	{
		attempt motion;
		performed move;
		u32 total = 0, optimal = 0;
	};

	// Allocation +0 names the move the game committed, independently of the input that tried to produce it.
	template <class Byte>
	std::string move_name(u32 address, Byte byte)
	{
		if (address < pbd::supported_game::data_block.begin || address > 0x7fffffc0)
			return {};
		std::string out;
		for (u32 index = 0; index < 64; ++index)
		{
			const auto code = static_cast<u32>(byte(address + index));
			if (!code)
				return out;
			if (code < 0x20 || code > 0x7e || code == '{' || code == '}' || code == '\t')
				return {};
			out += static_cast<char>(code);
		}
		return {};
	}

	std::string text(const result& value);

	class tracker
	{
		std::array<u16, capacity> history{};
		u32 clock = 0, size = 0;
		std::optional<attempt> pending;
		performed previous;
		u32 row = ~0u;

		std::optional<attempt> read_attempt(u16 button) const;

	public:
		void reset()
		{
			*this = {};
		}

		// One input the game actually played, facing-relative, with its current committed attack. Pauses never call this.
		std::optional<result> frame(u16 relative, u32 character_row, const performed& move);
	};
} // namespace pbd::practice::precision
