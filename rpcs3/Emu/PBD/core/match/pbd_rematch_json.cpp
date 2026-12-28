#include "Emu/PBD/core/match/pbd_rematch_json.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"

namespace pbd::rematch
{
	namespace
	{
		using pbd::json::exact_fields;
		using pbd::json::json_kind;

		bool read_selection(const json_value* value, selection& out)
		{
			return exact_fields(value, {"leftRow", "rightRow", "stageId"}) &&
			       pbd::json::number32(value->find("leftRow"), 0, supported_game::max_character_row, out.rows[0]) &&
			       pbd::json::number32(value->find("rightRow"), 0, supported_game::max_character_row, out.rows[1]) &&
			       pbd::json::number32(value->find("stageId"), 0, supported_game::max_stage_id, out.stage);
		}

		bool read_options(const json_value* value, options& out)
		{
			if (!exact_fields(value, {"roundsPerGame", "roundTimeIndex", "handicapPercent"}))
				return false;
			const auto* handicap = value->find("handicapPercent");
			return pbd::json::number32(value->find("roundsPerGame"), set_length::rounds_per_game, set_length::rounds_per_game, out.rounds) &&
			       pbd::json::number32(value->find("roundTimeIndex"), 0, max_time_index, out.time_index) &&
			       handicap->kind == json_kind::array && handicap->items.size() == 2 &&
			       pbd::json::number32(&handicap->items[0], full_handicap, full_handicap, out.handicap[0]) &&
			       pbd::json::number32(&handicap->items[1], full_handicap, full_handicap, out.handicap[1]);
		}

		json_value selection_json(const selection& value)
		{
			return json_value::object({{"leftRow", json_value::number(value.rows[0])}, {"rightRow", json_value::number(value.rows[1])},
				{"stageId", json_value::number(value.stage)}});
		}

		json_value options_json(const options& value)
		{
			return json_value::object({{"roundsPerGame", json_value::number(value.rounds)}, {"roundTimeIndex", json_value::number(value.time_index)},
				{"handicapPercent", json_value::array({json_value::number(value.handicap[0]), json_value::number(value.handicap[1])})}});
		}
	} // namespace

	std::optional<sealed_state> read_state(const json_value* value)
	{
		sealed_state out;
		if (!exact_fields(value, {"schema", "gameNumber", "epoch", "endFrame", "selection", "options"}) ||
			!pbd::json::is(value->find("schema"), "pbd-rematch-state-1") ||
			!pbd::json::number32(value->find("gameNumber"), 1, set_length::max_games, out.game) ||
			!pbd::json::number(value->find("epoch"), 0, max_serial - 1, out.epoch) ||
			!pbd::json::number32(value->find("endFrame"), 1, 0xffffffffu, out.end_frame) ||
			!read_selection(value->find("selection"), out.selected) ||
			!read_options(value->find("options"), out.rules))
			return {};
		return out;
	}

	std::optional<load> read_load(const json_value* value)
	{
		load out;
		if (!exact_fields(value, {"schema", "previousGame", "nextGame", "epoch", "endFrame", "selection", "options", "randomStage"}, {"repick"}) ||
			!pbd::json::is(value->find("schema"), "pbd-rematch-load-1") ||
			!pbd::json::number32(value->find("previousGame"), 1, set_length::max_games, out.previous_game) ||
			!pbd::json::number32(value->find("nextGame"), 1, set_length::max_games, out.next_game) ||
			!pbd::json::number(value->find("epoch"), 1, max_serial, out.epoch) ||
			!pbd::json::number32(value->find("endFrame"), 1, 0xffffffffu, out.end_frame) ||
			!read_selection(value->find("selection"), out.selected) ||
			!read_options(value->find("options"), out.rules) ||
			value->find("randomStage")->kind != json_kind::boolean)
			return {};
		out.random_stage = value->find("randomStage")->truth;
		// The optional repick field names the side that picks again; other loads omit it.
		if (const auto* side = value->find("repick"))
		{
			if (side->kind != json_kind::string || (side->text != "left" && side->text != "right") || out.random_stage)
				return {};
			out.repick = side->text == "right" ? 1u : 0u;
		}
		return out;
	}

	json_value state_json(const sealed_state& value)
	{
		return json_value::object({{"schema", json_value::string("pbd-rematch-state-1")}, {"gameNumber", json_value::number(value.game)},
			{"epoch", json_value::number(value.epoch)}, {"endFrame", json_value::number(value.end_frame)},
			{"selection", selection_json(value.selected)}, {"options", options_json(value.rules)}});
	}

	json_value load_json(const load& value)
	{
		auto out = json_value::object({{"schema", json_value::string("pbd-rematch-load-1")}, {"previousGame", json_value::number(value.previous_game)},
			{"nextGame", json_value::number(value.next_game)}, {"epoch", json_value::number(value.epoch)}, {"endFrame", json_value::number(value.end_frame)},
			{"selection", selection_json(value.selected)}, {"options", options_json(value.rules)},
			{"randomStage", json_value::boolean(value.random_stage)}});
		if (value.repick)
			out.fields.emplace_back("repick", json_value::string(*value.repick ? "right" : "left"));
		return out;
	}
} // namespace pbd::rematch
