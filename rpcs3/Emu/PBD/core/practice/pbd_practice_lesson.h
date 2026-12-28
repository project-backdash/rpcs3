#pragma once

#include <array>
#include <cstdint>

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/core/practice/pbd_practice_limits.h"

namespace pbd::practice
{
	enum class lesson_side : std::uint8_t
	{
		left,
		right
	};
	enum class lesson_stance : std::uint8_t
	{
		standing,
		crouching
	};
	enum class lesson_hit_condition : std::uint8_t
	{
		normal,
		counter
	};

	// The words the launcher's lesson files use for them.
	constexpr const char* lesson_text(lesson_side side) noexcept
	{
		return side == lesson_side::right ? "right" : "left";
	}
	constexpr const char* lesson_text(lesson_stance stance) noexcept
	{
		return stance == lesson_stance::crouching ? "crouching" : "standing";
	}
	constexpr const char* lesson_text(lesson_hit_condition condition) noexcept
	{
		return condition == lesson_hit_condition::counter ? "counter" : "normal";
	}

	struct lesson_setup
	{
		// Base IDs ordered player, dummy; side selects the player port, independently of current input facing.
		std::array<std::uint32_t, 2> characters{~0u, ~0u};
		std::uint32_t stage = ~0u;
		lesson_side side = lesson_side::left;
		lesson_stance stance = lesson_stance::standing;
		lesson_hit_condition hit_condition = lesson_hit_condition::normal;
	};
	struct lesson_game
	{
		lesson_setup setup;
		std::uint32_t mode = 0;
		bool in_match = false, paused = false;
	};
	enum class lesson_check : std::uint8_t
	{
		ready,
		invalid_setup,
		unsupported_stage,
		not_practice,
		not_ready,
		wrong_fighters,
		wrong_stage,
		wrong_side,
		wrong_stance,
		wrong_hit_condition
	};
	constexpr std::uint32_t lesson_play_port(lesson_side side, bool demonstration) noexcept
	{
		const std::uint32_t player = side == lesson_side::right ? 1 : 0;
		return demonstration ? player : 1 - player;
	}
	constexpr lesson_check check_lesson(const lesson_setup& requested, const lesson_game& game) noexcept
	{
		if (requested.characters[0] >= supported_game::character_count || requested.characters[1] >= supported_game::character_count ||
			requested.side > lesson_side::right || requested.stance > lesson_stance::crouching || requested.hit_condition > lesson_hit_condition::counter)
			return lesson_check::invalid_setup;
		if (!stage_rule::loadable(requested.stage))
			return lesson_check::unsupported_stage;
		if (game.mode != supported_game::practice_mode)
			return lesson_check::not_practice;
		if (!game.in_match || game.paused)
			return lesson_check::not_ready;
		if (game.setup.characters != requested.characters)
			return lesson_check::wrong_fighters;
		if (game.setup.stage != requested.stage)
			return lesson_check::wrong_stage;
		if (game.setup.side != requested.side)
			return lesson_check::wrong_side;
		if (game.setup.stance != requested.stance)
			return lesson_check::wrong_stance;
		if (game.setup.hit_condition != requested.hit_condition)
			return lesson_check::wrong_hit_condition;
		return lesson_check::ready;
	}
} // namespace pbd::practice
