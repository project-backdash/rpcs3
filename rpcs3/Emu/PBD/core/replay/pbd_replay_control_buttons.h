#pragma once

#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <cstdint>
#include <array>
#include <string_view>
#include <utility>

namespace pbd::replay_controls
{
	// The keys of playback_keyboard held in the game window (platform/input/pbd_replay_keys.cpp); 0 while a controller is active.
	std::uint16_t keyboard_word() noexcept;
	constexpr std::uint32_t taken_input_port(std::uint32_t side, std::uint32_t input_port) noexcept
	{
		return side >= 1 && side <= 2 ? (input_port >= 1 && input_port <= 2 ? input_port : side) : 0;
	}
	constexpr std::uint16_t taken_word(std::uint16_t game,
		const std::array<std::uint16_t, 2>& pads, std::uint32_t side) noexcept
	{
		return side >= 1 && side <= 2 && !(game & pad_bits::select) ?
		           static_cast<std::uint16_t>(game & pads[side - 1] & ~(pad_bits::start | pad_bits::select)) :
		           0;
	}
	// Foreground keys share the controllers' canonical word. Esc belongs to Settings; Triangle uses the player's keyboard map.
	// Both arrows move through menu rows. Up alone cycles the HUD during playback.
	inline constexpr std::uint16_t hud_button = pad_bits::up;
	inline constexpr std::array<std::pair<std::string_view, std::uint16_t>, 10> playback_keyboard{{
		{"Return", pad_bits::start},
		{"Space", pad_bits::start},
		{"Right", pad_bits::right},
		{"Left", pad_bits::left},
		{"]", pad_bits::r1},
		{"[", pad_bits::l1},
		{".", pad_bits::r2},
		{",", pad_bits::l2},
		{"Up", hud_button},
		{"Down", pad_bits::down},
	}};
} // namespace pbd::replay_controls
