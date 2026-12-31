#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <cstdint>

namespace pbd::replay_boot
{
	struct observation
	{
		std::uint32_t mode = 0, scene = 0, subscene = 0;
		std::uint64_t elapsed_ms = 0;
		bool readable = false;
	};
	// The setup takes its VS checkpoint only once the select screen has held for this many polls: the screen's own loading
	// finishes meanwhile, and the game's resource request is refused while it runs. A replay waits as long before it starts.
	inline constexpr std::uint32_t select_hold_boundaries = 120;
	inline bool ready(const observation& value) noexcept
	{
		return value.readable && value.mode == pbd::supported_game::versus_mode && value.scene == pbd::supported_game::scene::character_select &&
		       value.subscene == pbd::supported_game::scene::nothing_pending;
	}
	// Waiting leaves title/menu input to the ordinary game. A battle is never a fresh replay entry.
	inline const char* refusal(const observation& value) noexcept
	{
		const bool expired = value.elapsed_ms >= 120000;
		if (!value.readable)
			return expired ? "replay_start_unreadable" : nullptr;
		if (pbd::supported_game::battle_scene(value.scene))
			return "replay_start_in_battle";
		if (expired && !ready(value))
			return "replay_start_timeout";
		return nullptr;
	}

	// Consecutive boundaries on the held select screen.
	struct select_hold
	{
		std::uint32_t boundaries = 0;

		bool observe(const observation& value) noexcept
		{
			boundaries = ready(value) ? boundaries + 1 : 0;
			return boundaries >= select_hold_boundaries;
		}
	};
} // namespace pbd::replay_boot
