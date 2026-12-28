#pragma once

#include "util/types.hpp"

#include <array>

class ppu_thread;

namespace pbd::fighter_side
{
	// The code that projects a fighter's screen X, and the rule that compares the two fighters' (read relies on both).
	inline constexpr u32 screen_projection = 0x28ab40, side_rule = 0x808d8;
	// The rest of the code read_input relies on, checked with side_rule: the routine after the rule and the battle code
	// that takes and applies each fighter's side.
	inline constexpr std::array<u32, 4> input_side_code{0x808fc, 0x15504, 0xed09c, 0xed1ec};
	struct screen_sides
	{
		std::array<s32, 2> projected_x{};
		std::array<bool, 2> on_right{}; // Indexed by fighter/player port, not by screen position.
	};
	// Read on the owner frame boundary, then retain the sample alongside that frame's inputs.
	// The game's projection already includes its current camera and fighter transform. Ties/loading return false.
	bool read(const ppu_thread& owner, u64 generation, screen_sides& out) noexcept;
	// The side the game converts each fighter's pad directions with (see read_input): true reads Left as forward, false
	// reads Right as forward. Indexed by fighter/player port.
	struct input_sides
	{
		std::array<bool, 2> on_right{};
	};
	// Read at a frame boundary in a fight: the sides the next frame converts this boundary's words with. Plain memory reads
	// (no camera or render state), so it answers on every fight boundary; false outside a fight or on unverified code.
	bool read_input(u64 generation, input_sides& out) noexcept;
} // namespace pbd::fighter_side
