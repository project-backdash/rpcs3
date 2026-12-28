#pragma once

#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"

namespace pbd::replay_notices
{
	using placements = std::array<std::optional<pbd::rank_stakes::placement>, 2>;
	using json = pbd::json::json_value;

	// Missing in older recordings; a null side explicitly names an already placed player.
	std::optional<placements> read(const json* value);

	// Capture exactly the Ranked counts the current game's notices draw, at its immutable start.
	std::optional<json> capture(const pbd::set_notices::snapshot& shown, std::uint64_t generation);
	pbd::set_notices::snapshot compose(const placements& recorded, std::uint32_t scene, std::uint32_t pending,
		bool first_intro, const std::array<bool, 2>& drawn, const std::array<bool, 2>& promoted,
		const std::array<std::uint32_t, 2>& stakes);
} // namespace pbd::replay_notices
