#pragma once

#include "Emu/PBD/emulator/game/pbd_game_lifecycle.h"
#include "Emu/PBD/core/practice/pbd_practice_walls.h"

#include <bit>
#include <cmath>
#include <numbers>

namespace pbd::practice
{
	// Native yaw 0 faces +Z, and the 16-bit facing spans a full turn.
	inline pbd::game_lifecycle::actor_placement facing_placement(pbd::practice::walls::point at,
		pbd::practice::walls::point forward) noexcept
	{
		const float yaw = std::atan2(forward.x, forward.z);
		const auto facing = std::bit_cast<s16>(static_cast<u16>(std::lround(yaw * (32768.f / std::numbers::pi_v<float>))));
		return {static_cast<s32>(std::bit_cast<u32>(at.x)), 0, static_cast<s32>(std::bit_cast<u32>(at.z)), facing, std::bit_cast<u32>(yaw)};
	}

	// The pair a restart writes with Restart Settings' variant; a dummy turned away looks along the line from P1, or
	// turns half a turn on P1's own spot.
	std::array<pbd::game_lifecycle::actor_placement, 2> arranged(std::array<pbd::game_lifecycle::actor_placement, 2> pair,
		pbd::game_lifecycle::placement_variant variant) noexcept;

	std::optional<pbd::game_lifecycle::placement_token> random_destination(
		const pbd::practice::walls::boundary& arena, const pbd::game_lifecycle::practice_reset& command,
		std::array<u32, 2> actor_addresses, pbd::game_lifecycle::receipt* result = nullptr);
} // namespace pbd::practice
