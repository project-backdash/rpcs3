#pragma once

#include "Emu/PBD/core/util/pbd_json.h"

#include <cstdint>
#include <string>

namespace pbd::practice::pad
{
	struct sample
	{
		std::uint32_t boundary = 0, host = 0, pad = 0, pressed = 0, state = 0;
		bool menu = false, claimed = false, other_claim = false, ignore = false;
		bool restart_ignore = false, anchor = false, in_match = false;
	};
	inline std::string trace(const sample& row)
	{
		return pbd::json::object_writer{}
		    .string("type", "practice_pad")
		    .integer("boundary", row.boundary)
		    .integer("host", row.host)
		    .integer("pad", row.pad)
		    .integer("pressed", row.pressed)
		    .integer("state", row.state)
		    .boolean("menu", row.menu)
		    .boolean("claimed", row.claimed)
		    .boolean("other_claim", row.other_claim)
		    .boolean("ignore", row.ignore)
		    .boolean("restart_ignore", row.restart_ignore)
		    .boolean("anchor", row.anchor)
		    .boolean("in_match", row.in_match)
		    .line();
	}
} // namespace pbd::practice::pad
