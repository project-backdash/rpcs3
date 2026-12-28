#include "Emu/PBD/core/match/pbd_set_event_payload.h"

#include "Emu/PBD/core/match/pbd_rematch_json.h"
#include "Emu/PBD/core/match/pbd_set_length.h"
#include "Emu/PBD/core/util/pbd_base64.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <array>
#include <cstddef>

namespace pbd::set_channel
{
	bool pad_data(const json_value* value, std::uint32_t frames)
	{
		if (!value || value->kind != json_kind::string || frames < 1 || frames > 240)
			return false;
		const auto& text = value->text;
		const std::size_t bytes = static_cast<std::size_t>(frames) * 8;
		if (text.size() != (bytes * 8 + 5) / 6)
			return false;
		return pbd::base64::read(text, pbd::base64::alphabet::url, [](std::uint8_t) {});
	}

	bool event_payload_reader::game_number()
	{
		return number32(value.find("gameNumber"), 1, set_length::max_games, game);
	}

	bool event_payload_reader::picks()
	{
		if (in_game(expected))
			return number32(value.find("stageId"), 0, max_stage_id, stage) &&
			       number32(value.find("leftCharacterRow"), 0, max_character_row, left) &&
			       number32(value.find("rightCharacterRow"), 0, max_character_row, right);
		return number32(value.find("stageId"), expected.stage_id, expected.stage_id, stage) &&
		       number32(value.find("leftCharacterRow"), expected.left.row, expected.left.row, left) &&
		       number32(value.find("rightCharacterRow"), expected.right.row, expected.right.row, right);
	}

	bool event_payload_reader::winner()
	{
		return is(value.find("winner"), "left") || is(value.find("winner"), "right");
	}

	bool event_payload_reader::game_preparing()
	{
		const auto* start = value.find("start");
		const auto* clean = value.find("cleanStart");
		const auto* required = start ? start->find("roundWitnessRequired") : nullptr;
		return game_number() && start && start->kind == json_kind::object && clean && clean->kind == json_kind::object &&
		       is(start->find("encoding"), "pbd-spectator-start-v1") && required && required->kind == json_kind::boolean &&
		       required->truth && !start->find("nativeRound") && !value.find("stageId") &&
		       !value.find("leftCharacterRow") && !value.find("rightCharacterRow");
	}

	bool event_payload_reader::game_result()
	{
		score rounds;
		if (!game_number() || !picks() || !parse_score(value.find("roundWins"), expected.rounds_per_game, rounds))
			return false;
		if (const auto* state = value.find("rematchState"))
		{
			const auto actual = pbd::rematch::read_state(state);
			std::uint32_t end = 0;
			if (!actual || !number32(value.find("finalFrame"), 1, 0xffffffffu, end) || actual->end_frame != end)
				return false;
			if (actual->game != game || actual->selected.rows != std::array{left, right} || actual->selected.stage != stage)
				return false;
		}
		// A drawn game names no winner: both fighters reached the rounds to win on the same final round (a double K.O. or a
		// time-out with equal health). It does not count, and the lobby plays the same game number again.
		if (const auto* outcome = value.find("outcome"))
		{
			const auto* named = value.find("winner");
			return is(outcome, "draw") && named && named->kind == json_kind::null &&
			       rounds.left == expected.rounds_per_game && rounds.right == expected.rounds_per_game;
		}
		return winner() && (is(value.find("winner"), "left") ? rounds.left == expected.rounds_per_game && rounds.right < expected.rounds_per_game :
															   rounds.right == expected.rounds_per_game && rounds.left < expected.rounds_per_game);
	}

	bool event_payload_reader::set_ended()
	{
		score games;
		return is(value.find("reason"), "completed") && winner() && parse_score(value.find("score"), expected.first_to_games, games) &&
		       (is(value.find("winner"), "left") ? games.left == expected.first_to_games && games.right < expected.first_to_games :
												   games.right == expected.first_to_games && games.left < expected.first_to_games);
	}

	bool event_payload_reader::leave()
	{
		// The optional cause names what ended the game: the leave chord, the launcher's stop file or the game window's close.
		// The launcher can then tell a stop it wrote for its own reasons from one the player asked for.
		const auto* cause = value.find("cause");
		// peer_wait: the player left while this PC waited for the other PC's game (the waiting box's Leave); it has no cause.
		if (is(value.find("action"), "peer_wait"))
			return !cause;
		if (cause && !is(cause, "start_select") && !is(cause, "stop_request") && !is(cause, "window_closed"))
			return false;
		return is(value.find("action"), "leave_seat");
	}

	bool event_payload_reader::confirmed_inputs()
	{
		std::uint32_t count = 0;
		const auto* digest = value.find("digest");
		return expected.publish_confirmed_inputs && game_number() && is(value.find("side"), expected.local_side == side::left ? "left" : "right") &&
		       number(value.find("firstFrame"), 0, max_safe_integer - 240, first) && number32(value.find("frameCount"), 1, 240, count) &&
		       is(value.find("encoding"), "pbd-pad-v1") && pad_data(value.find("data"), count) &&
		       digest && digest->kind == json_kind::string && pbd::json::is_sha256(digest->text);
	}

	bool event_payload_reader::valid(std::string_view type)
	{
		if (value.kind != json_kind::object)
			return false;
		if (type == "game_preparing")
			return game_preparing();
		if (type == "game_started")
			return game_number() && picks();
		if (type == "game_result")
			return game_result();
		if (type == "between_games_ready")
			return game_number();
		if (type == "set_ended")
			return set_ended();
		if (type == "leave")
			return leave();
		if (type == "confirmed_inputs")
			return confirmed_inputs();
		if (type == "contract_error")
			return identifier(value.find("code")) && plain_text(value.find("detail"), 0, 1024);
		if (type == "command_applied")
			return number(value.find("commandSerial"), 1, max_safe_integer, serial);
		return false;
	}
} // namespace pbd::set_channel
