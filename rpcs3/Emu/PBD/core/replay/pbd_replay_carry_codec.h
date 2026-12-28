#pragma once

#include "Emu/PBD/core/replay/pbd_replay_carry_fields.h"

namespace pbd::replay_carry
{
	// Reads the fields a game start holds; one the file leaves out stays absent.
	decode_result decode_game_values(const json& root);
	json encode_game_values(const game_values& saved);
} // namespace pbd::replay_carry
