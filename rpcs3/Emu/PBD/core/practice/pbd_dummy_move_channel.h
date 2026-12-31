#pragma once

#include "Emu/PBD/core/practice/pbd_dummy_move.h"

#include <string>
#include <vector>

namespace pbd::practice::dummy_move
{
	struct picker_row
	{
		u32 id = 0;
		std::string name, command;
		bool selectable = false;
		u32 variants = 0;
	};
	struct picker_catalog
	{
		std::string generation;
		u32 character = 0, row = 0;
		std::vector<picker_row> moves;
	};
	// What the launcher reads about the running Practice (moves/status.json). It takes the player's character from it.
	std::string picker_status(const picker_catalog& catalog, const settings& reactions, u32 player_row);
} // namespace pbd::practice::dummy_move
