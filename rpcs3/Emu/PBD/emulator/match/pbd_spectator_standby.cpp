#include "stdafx.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_json.h"

namespace pbd::spectator_standby
{
	std::string ready_text(const ready& value)
	{
		const auto policy = pbd::json::object_writer{}
		                        .boolean("sessionStartSkip", value.input.start_skip)
		                        .boolean("exitGate", value.input.exit_gate)
		                        .boolean("keyedDraws", false)
		                        .integer("battleClockVersion", value.input.battle_clock_version)
		                        .integer("menuHashMask", value.input.menu_hash_mask)
		                        .text();
		return pbd::json::object_writer{}
		    .string("schema", schema)
		    .string("type", "ready")
		    .string("nativeGeneration", std::to_string(value.native_generation))
		    .integer("owner", value.owner)
		    .integer("origin", 0)
		    .integer("scene", pbd::supported_game::scene::character_select)
		    .integer("subscene", pbd::supported_game::scene::nothing_pending)
		    .string("checkpointSha256", value.checkpoint)
		    .string("emulatorSha256", value.emulator)
		    .string("recipeSha256", value.recipe)
		    .value("inputPolicy", policy)
		    .line();
	}
} // namespace pbd::spectator_standby
