#include "Emu/PBD/core/match/pbd_rematch.h"

#include "Emu/PBD/core/match/pbd_stage_rule.h"

namespace pbd::rematch
{
	readiness_gate gate_resource(bool peer_rematch, bool spectator_hold, bool valid_handle, bool ready, bool peer_hold)
	{
		return {peer_rematch && valid_handle && ready,
			valid_handle && (spectator_hold || (peer_rematch && ready && peer_hold))};
	}

	bool valid(const selection& value)
	{
		return value.rows[0] <= supported_game::max_character_row && value.rows[1] <= supported_game::max_character_row && stage_rule::loadable(value.stage);
	}

	bool valid(const options& value)
	{
		return value.rounds == set_length::rounds_per_game && value.time_index <= max_time_index &&
		       value.handicap == std::array<u32, 2>{full_handicap, full_handicap};
	}

	bool valid(const sealed_state& value)
	{
		return value.game >= 1 && value.game <= set_length::max_games && value.end_frame && value.epoch < max_serial &&
		       valid(value.selected) && valid(value.rules);
	}

	bool valid(const load& value)
	{
		return value.previous_game >= 1 && value.previous_game <= set_length::max_games && value.next_game >= 1 && value.next_game <= set_length::max_games &&
		       value.end_frame && value.epoch && value.epoch <= max_serial && valid(value.selected) && valid(value.rules) &&
		       (!value.repick || (*value.repick <= 1 && !value.random_stage));
	}

	bool matches(const load& value, const selection& applied)
	{
		for (u32 side = 0; side < 2; ++side)
			if (value.repick != side && applied.rows[side] != value.selected.rows[side])
				return false;
		return applied.stage == value.selected.stage;
	}

	error validate(const load& requested, const sealed_state& previous, bool draw, bool next_set)
	{
		if (!valid(previous))
			return error::invalid_state;
		if (!valid(requested))
			return error::invalid_load;
		if (requested.previous_game != previous.game || requested.next_game != (next_set ? 1u : previous.game + (draw ? 0u : 1u)) ||
			(next_set && (draw || requested.repick)))
			return error::stale_game;
		// Draws repeat a game number, so only a separate epoch can reject an already consumed load.
		if (requested.epoch != previous.epoch + 1)
			return error::stale_epoch;
		if (requested.end_frame != previous.end_frame)
			return error::changed_end;
		if (requested.selected.rows != previous.selected.rows)
			return error::changed_fighters;
		if (requested.rules != previous.rules)
			return error::changed_options;
		if (requested.random_stage ? draw || requested.selected.stage == previous.selected.stage :
									 requested.selected.stage != previous.selected.stage)
			return error::changed_stage;
		if (requested.repick && draw)
			return error::repick_after_draw;
		return error::none;
	}
} // namespace pbd::rematch
