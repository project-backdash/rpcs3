#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <atomic>
#include <string_view>

// Whether the game that is running is the supported title. RPCS3's own files ask this before they act for a session.
// ARCHITECTURE.md names the changes that reach every game.
namespace pbd::supported_title
{
	namespace detail
	{
		inline std::atomic<bool> booted{false};
	}

	// A boot reports the title id it read from PARAM.SFO, or none, before it compiles or runs any of the game's code.
	inline void note_boot(std::string_view title_id) noexcept
	{
		detail::booted.store(title_id == supported_game::title_id, std::memory_order_relaxed);
	}

	inline bool running() noexcept
	{
		return detail::booted.load(std::memory_order_relaxed);
	}
} // namespace pbd::supported_title
