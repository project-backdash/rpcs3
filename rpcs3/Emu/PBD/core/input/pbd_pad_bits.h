#pragma once

#include <cstdint>

// A controller as one 16-bit word: the PS3 pad's first digital byte (CELL_PAD_BTN_OFFSET_DIGITAL1) high and its second
// (CELL_PAD_BTN_OFFSET_DIGITAL2) low. pbd_local_pad_word() returns it, the game's input ring holds it and replays store it.
namespace pbd::pad_bits
{
	using word = std::uint16_t;

	inline constexpr word l2 = 0x0001, r2 = 0x0002, l1 = 0x0004, r1 = 0x0008;
	inline constexpr word triangle = 0x0010, circle = 0x0020, cross = 0x0040, square = 0x0080;
	inline constexpr word select = 0x0100, l3 = 0x0200, r3 = 0x0400, start = 0x0800;
	inline constexpr word up = 0x1000, right = 0x2000, down = 0x4000, left = 0x8000;

	// The game's four attacks are the face buttons: 1 Square, 2 Triangle, 3 Cross and 4 Circle.
	inline constexpr word face = square | triangle | cross | circle;
	inline constexpr word directions = up | right | down | left;
	inline constexpr word digital1 = select | l3 | r3 | start | directions;
	inline constexpr word digital2 = l2 | r2 | l1 | r1 | face;
	// Every bit but the directions.
	inline constexpr word buttons = digital2 | select | l3 | r3 | start;

	// What the input update stores as a port's held mask: the word without L1, L2, R1 and R2, and without either pair of
	// opposite directions held together.
	inline constexpr std::uint32_t mapped_mask(std::uint32_t raw) noexcept
	{
		constexpr std::uint32_t kept = digital1 | face, vertical = up | down, horizontal = left | right;
		std::uint32_t value = raw & kept;
		if ((value & vertical) == vertical)
			value &= ~vertical;
		if ((value & horizontal) == horizontal)
			value &= ~horizontal;
		return value;
	}
} // namespace pbd::pad_bits
