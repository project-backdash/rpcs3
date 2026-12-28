#pragma once

#include "Emu/PBD/core/match/pbd_rematch.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <optional>

namespace pbd::rematch
{
	using pbd::json::json_value;

	std::optional<sealed_state> read_state(const json_value* value);
	std::optional<load> read_load(const json_value* value);
	json_value state_json(const sealed_state& value);
	json_value load_json(const load& value);
} // namespace pbd::rematch
