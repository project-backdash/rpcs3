#include "Emu/PBD/core/practice/pbd_dummy_move_channel.h"

#include "Emu/PBD/core/practice/pbd_dummy_move_store.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::practice::dummy_move
{
	std::string picker_status(const picker_catalog& catalog, const settings& reactions, u32 player_row)
	{
		using json::json_value;
		auto moves = json_value::array();
		for (const auto& row : catalog.moves)
			moves.items.push_back(json_value::object({{"id", json_value::number(row.id)}, {"name", json_value::string(row.name)},
				{"command", json_value::string(row.command)}, {"selectable", json_value::boolean(row.selectable)},
				{"variants", json_value::number(row.variants)}}));
		return json::serialize(json_value::object({{"schema", json_value::string("pbd-practice-move-list-1")},
				   {"generation", json_value::string(catalog.generation)}, {"character", json_value::number(catalog.character)},
				   {"row", json_value::number(catalog.row)}, {"playerRow", json_value::number(player_row)},
				   {"moves", std::move(moves)}, {"reactions", encode(reactions)},
				   // The launcher refuses a list without these two.
				   {"ack", json_value::string("")}, {"error", json_value::string("")}})) +
		       '\n';
	}
} // namespace pbd::practice::dummy_move
