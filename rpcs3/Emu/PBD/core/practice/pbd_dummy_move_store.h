#pragma once

#include "Emu/PBD/core/practice/pbd_dummy_move.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::practice::dummy_move
{
	std::optional<reaction> read_reaction(const json::json_value* value);
	std::optional<settings> read_settings(const json::json_value* value);
	json::json_value encode(const reaction& value);
	json::json_value encode(const settings& value);
} // namespace pbd::practice::dummy_move
