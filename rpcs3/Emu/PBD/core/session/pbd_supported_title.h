#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <atomic>
#include <string_view>

namespace pbd::supported_title
{
	namespace detail
	{
		inline std::atomic<const executables::profile*> booted{nullptr};
	}

	inline void note_boot(const executables::profile* profile) noexcept
	{
		detail::booted.store(profile, std::memory_order_release);
	}

	inline const executables::profile* loaded() noexcept
	{
		return detail::booted.load(std::memory_order_acquire);
	}

	// All fixed-address DR helpers are unavailable until the actual ELF selects this driver.
	inline bool running() noexcept
	{
		return executables::native_driver(loaded());
	}
} // namespace pbd::supported_title
