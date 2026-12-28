#pragma once

// What playback uses of a dummy recording, and how often each slot plays.

#include "Emu/PBD/core/practice/pbd_practice_limits.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace pbd::practice::controls
{
	// The take without the stop chord's tail (record_stop). Playback and the neutral measures use this body; the take
	// itself keeps every frame it recorded.
	std::span<const std::uint16_t> take_body(std::span<const std::uint16_t> original, std::size_t chord_tail) noexcept;

	// With Trim Neutral, playback drops only the neutral frames before the first input and after the last; everything
	// between stays.
	std::size_t leading_neutral_frames(std::span<const std::uint16_t> original) noexcept;
	std::size_t trailing_neutral_frames(std::span<const std::uint16_t> original) noexcept;
	// The counts are clamped, so stale or oversized counts can never reach outside the take. An all-neutral take trims to
	// nothing.
	std::span<const std::uint16_t> playback_frames(std::span<const std::uint16_t> original,
		std::size_t leading, std::size_t trailing, bool trim) noexcept;
	// An action needs at least one input. An all-neutral take (kept with Trim Neutral off) would only stand still, so it is
	// never scheduled as an action and cannot keep playback running on its own.
	bool has_input(std::span<const std::uint16_t> frames) noexcept;

	// Zero weights represent empty slots and those at Frequency 0.
	bool playback_available(const std::array<unsigned, slot_count>& weights) noexcept;

	// Largest remainders ensure the eight displayed integer percentages sum to exactly 100, including unequal weights.
	std::array<unsigned, slot_count> percentages(const std::array<unsigned, slot_count>& weights);
} // namespace pbd::practice::controls
