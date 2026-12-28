#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/System.h"

// Whether the game that is running is the supported executable itself. Ask this before reading, writing or calling at a
// fixed address in it. What only concerns the title asks supported_title::running() (pbd_supported_title.h), which holds
// for another version of the game too.
namespace pbd::supported_executable
{
	inline bool running() noexcept
	{
		return Emu.GetTitleID() == supported_game::title_id && Emu.GetExecutableHash() == supported_game::executable_hash;
	}
} // namespace pbd::supported_executable
