#include "Emu/PBD/core/match/pbd_set_commands.h"

#include "Emu/PBD/core/match/pbd_set_length.h"

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <utility>

namespace pbd::set_channel
{
	namespace
	{
		// A command's repeated stage (the object form) may only state the set's own stage rule.
		bool repeats_stage(const json_value& stage, const manifest& expected)
		{
			std::uint32_t id = 0;
			if (in_game(expected))
				return is_in_game_stage(&stage);
			return number32(stage.find("id"), expected.stage_id, expected.stage_id, id) && is(stage.find("rule"), "fixed");
		}

		// A repeated "character" may only state the set's own: none in an in-game set, the fighter's id and row in a fixed one.
		bool repeats_character(const json_value* character, const fighter& expected_fighter, const manifest& expected)
		{
			std::uint32_t row = 0;
			if (in_game(expected))
				return !character || character->kind == json_kind::null;
			return character && is(character->find("id"), expected_fighter.character_id) &&
			       number32(character->find("row"), expected_fighter.row, expected_fighter.row, row);
		}

		// A command's repeated "left" and "right" may only state the set's own members and, in a fixed set, its characters.
		bool repeats_fighters(const json_value& value, const manifest& expected)
		{
			using player = std::pair<std::string_view, const pbd::set_channel::fighter*>;
			for (const auto& [key, fighter] : {player{"left", &expected.left}, player{"right", &expected.right}})
			{
				if (const auto* repeated = value.find(key))
				{
					if (!is(repeated->find("memberId"), fighter->member_id) || !repeats_character(repeated->find("character"), *fighter, expected))
						return false;
				}
			}
			return true;
		}

		// next_set's optional per-side rank and PLAYER DATA record for the new set; memberId and character may only repeat
		// the set's own.
		std::string_view read_next_fighters(const json_value& value, const manifest& expected, command& out)
		{
			using player = std::tuple<std::string_view, const pbd::set_channel::fighter*, std::size_t>;
			for (const auto& [key, fighter, index] : {player{"left", &expected.left, 0}, player{"right", &expected.right, 1}})
			{
				const auto* repeated = value.find(key);
				if (!repeated)
					continue;
				if (repeated->kind != json_kind::object)
					return "bad_next_set";
				const auto* member = repeated->find("memberId");
				const auto* character = repeated->find("character");
				if ((member && !is(member, fighter->member_id)) || (character && !repeats_character(character, *fighter, expected)))
					return "changed_set_values";
				if (const auto* rank = repeated->find("rank"); rank && rank->kind != json_kind::null)
				{
					std::uint32_t held = 0;
					if (!number32(rank, 0, max_rank, held))
						return "bad_next_set";
					out.ranks[index] = held;
				}
				if (const auto* ranks = repeated->find("ranks"))
				{
					out.rank_tables[index] = read_rank_table(ranks);
					if (!out.rank_tables[index])
						out.ignored.push_back("next_set." + std::string(key) + ".ranks");
				}
				read_records(*repeated, "next_set." + std::string(key), in_game(expected), out.records[index], out.record_tables[index], out.ignored);
			}
			return {};
		}

		// A new set starts at game 1 at 0-0. An optional sealed Rematch load keeps its fighters and loads its next stage directly.
		std::string_view read_next_set(const json_value& value, const manifest& expected, command& out)
		{
			out.kind = command_kind::next_set;
			const auto* set = value.find("nextSetId");
			const auto* match = value.find("matchId");
			const auto* rules = value.find("rules");
			if (!identifier(set) || !identifier(match) || set->text == expected.set_id || match->text == expected.match_id ||
				!number32(value.find("gameNumber"), 1, 1, out.game_number) || !parse_score(value.find("score"), 0, out.games) ||
				!rules || !number32(rules->find("firstToGames"), 1, set_length::max_first_to, out.first_to_games) || value.find("replay"))
				return "bad_next_set";
			if (const auto* load = value.find("load"))
			{
				out.rematch = pbd::rematch::read_load(load);
				if (!out.rematch || out.rematch->previous_game != expected.game_number || out.rematch->next_game != 1 || out.rematch->repick)
					return "bad_rematch_load";
			}
			out.next_set_id = set->text;
			out.next_match_id = match->text;
			std::uint32_t rounds = 0;
			bool allow = false;
			const auto* stage = value.find("stage");
			const auto* jinpachi = rules->find("allowJinpachi");
			if (!number32(rules->find("roundsPerGame"), expected.rounds_per_game, expected.rounds_per_game, rounds) ||
				(jinpachi && (!boolean(jinpachi, allow) || allow != expected.allow_jinpachi)) ||
				(stage && (stage->kind != json_kind::object || !repeats_stage(*stage, expected))))
				return "changed_set_values";
			return read_next_fighters(value, expected, out);
		}

		std::string_view read_continuation(const json_value& value, const manifest& expected, command& out, std::uint32_t current_game)
		{
			out.kind = command_kind::continue_game;
			// A drawn game does not count: it is played again with the same number and an unchanged score, and says so explicitly.
			// Without the marker a continuation is always the next game.
			if (const auto* replay = value.find("replay"))
			{
				if (!is(replay, "draw"))
					return "bad_next_game";
				out.replay = true;
			}
			if (!number32(value.find("gameNumber"), out.replay ? 1u : 2u, set_length::max_games, out.game_number) ||
				out.game_number != current_game + (out.replay ? 0u : 1u) ||
				!parse_score(value.find("score"), expected.first_to_games - 1, out.games) ||
				out.game_number != out.games.left + out.games.right + 1 ||
				(out.replay && (out.games.left != expected.games.left || out.games.right != expected.games.right)))
				return "bad_next_game";
			if (const auto* load = value.find("load"))
			{
				out.rematch = pbd::rematch::read_load(load);
				// A repick (the loser of the last game picks again) needs the stock select, a loser and the last game's stage:
				// never a fixed set, a drawn game's replay or a random stage.
				if (!out.rematch || out.rematch->previous_game != current_game || out.rematch->next_game != out.game_number ||
					(out.replay && out.rematch->random_stage) || value.find("stage") ||
					(out.rematch->repick && (!in_game(expected) || out.replay || out.rematch->random_stage)))
					return "bad_rematch_load";
			}
			// Repeated set values may only repeat the original selection; the one exception is "random" for an in-game
			// set's next stage. Anything else ends the set with invalid_command.
			if (const auto* stage = value.find("stage"); stage && stage->kind == json_kind::string)
			{
				if (!is(stage, "random") || !in_game(expected) || out.replay)
					return "bad_random_stage";
				out.random_stage = true;
			}
			else if (stage && !repeats_stage(*stage, expected))
				return "changed_set_values";
			if (!repeats_fighters(value, expected))
				return "changed_set_values";
			if (const auto* rules = value.find("rules"))
			{
				std::uint32_t first = 0, rounds = 0;
				if (!number32(rules->find("firstToGames"), expected.first_to_games, expected.first_to_games, first) ||
					!number32(rules->find("roundsPerGame"), expected.rounds_per_game, expected.rounds_per_game, rounds))
					return "changed_set_values";
				if (const auto* repeated = rules->find("allowJinpachi"))
				{
					bool allow = false;
					if (!boolean(repeated, allow) || allow != expected.allow_jinpachi)
						return "changed_set_values";
				}
			}
			return {};
		}

		std::string_view read_post_set(const json_value& value, command& out)
		{
			out.kind = command_kind::show_post_set;
			// The menu file draws the choices; here the command only has to keep the contract.
			const bool winner = is(value.find("role"), "winner");
			if (!winner && !is(value.find("role"), "loser"))
				return "bad_role";
			bool challenger = false;
			if (!boolean(value.find("challengerWaiting"), challenger))
				return "bad_challenger";
			const auto* actions = value.find("allowedActions");
			if (!actions || actions->kind != json_kind::array || actions->items.empty() || actions->items.size() > 8)
				return "bad_actions";
			std::vector<std::string_view> seen;
			for (const auto& action : actions->items)
			{
				if (!plain_text(&action, 1, 32))
					return "bad_actions";
				// join_battle: the next set against the same opponent (next_set), offered to both players.
				const bool common = action.text == "rematch_same" || action.text == "leave_seat" || action.text == "watch" ||
				                    action.text == "leave_queue" || action.text == "join_battle";
				const bool loser = action.text == "random_other" || action.text == "change_fighter";
				if ((!common && !loser) || (winner && loser) || std::find(seen.begin(), seen.end(), action.text) != seen.end())
					return "bad_actions";
				seen.push_back(action.text);
			}
			return {};
		}

		std::string_view read_end_reason(const json_value& value, command& out, const json_value* type)
		{
			out.kind = is(type, "end_set") ? command_kind::end_set : command_kind::choice_rejected;
			if (!plain_text(value.find("reason"), 1, 128))
				return "bad_reason";
			out.reason = value.find("reason")->text;
			if (out.kind == command_kind::end_set && out.reason != "completed" && out.reason != "left" && out.reason != "service_lost" &&
				out.reason != "result_disputed")
				return "bad_reason";
			return {};
		}

		std::string_view read_chat(const json_value& value, command& out)
		{
			out.kind = command_kind::chat_overlay;
			if (!boolean(value.find("visible"), out.visible))
				return "bad_chat";
			// A message that cannot be shown is left out; it must not end the set.
			bool left_out = false;
			auto additions = pbd::corner_chat::read_additions(value.find("additions"), left_out);
			if (!additions)
				return "bad_chat";
			out.additions = std::move(*additions);
			if (left_out)
				out.ignored.push_back("chat_overlay.additions");
			return {};
		}

		std::string_view read_stream(const json_value& value, command& out)
		{
			out.kind = command_kind::stream_status;
			if (!plain_text(value.find("status"), 1, 32))
				return "bad_stream_status";
			out.status = value.find("status")->text;
			if (out.status != "active" && out.status != "paused_slow" && out.status != "ended" && out.status != "suspended")
				return "bad_stream_status";
			return {};
		}

		std::string_view read_cards(const json_value& value, command& out)
		{
			// Card visibility, set mode and fighter captions; player names and set rules come from the manifest.
			out.kind = command_kind::vs_cards;
			if (!boolean(value.find("visible"), out.visible))
				return "bad_vs_cards";
			// The cards show nothing else of a player's side; the language and region that the launcher names are not read.
			constexpr std::size_t max_character_bytes = 24;
			for (const auto& [key, index] : {std::pair<std::string_view, std::size_t>{"left", 0}, {"right", 1}})
			{
				const auto* card = value.find(key);
				// The fighter's caption (ranked-notices-1): 1..24 bytes of printable ASCII.
				if (const auto* character = card ? card->find("character") : nullptr)
				{
					const bool ascii = plain_text(character, 1, max_character_bytes) &&
					                   std::all_of(character->text.begin(), character->text.end(), [](char c)
										   {
											   return static_cast<unsigned char>(c) <= 0x7e;
										   });
					if (ascii)
						out.characters[index] = character->text;
					else
						out.ignored.push_back("vs_cards." + std::string(key) + ".character");
				}
			}
			if (const auto* mode = value.find("mode"))
			{
				if (is(mode, "ranked"))
					out.mode = card_mode::ranked;
				else if (is(mode, "quick"))
					out.mode = card_mode::quick;
				else
					out.ignored.push_back("vs_cards.mode");
			}
			return {};
		}

		std::string_view read_stakes(const json_value& value, command& out)
		{
			// A Ranked set's stakes (display only): what a set win and loss give each player. Each command replaces the
			// last; a side's optional record is not part of the stakes word.
			out.kind = command_kind::rank_stakes;
			for (const auto& [key, index] : {std::pair<std::string_view, std::size_t>{"left", 0}, {"right", 1}})
			{
				const auto* side = value.find(key);
				const auto stakes = pbd::rank_stakes::read_side(side);
				if (!stakes)
					return "bad_rank_stakes";
				out.stakes[index] = *stakes;
				// The placing player's count (ranked-notices-1), display only.
				out.placements[index] = pbd::rank_stakes::read_placement(side->find("placement"));
				if (const auto* given = side->find("placement"); given && given->kind != json_kind::null && !out.placements[index])
					out.ignored.push_back("rank_stakes." + std::string(key) + ".placement");
				read_records(*side, "rank_stakes." + std::string(key), false, out.records[index], out.record_tables[index], out.ignored);
			}
			return {};
		}
	} // namespace

	result<command> parse_command(std::string_view text, const manifest& expected, std::uint64_t serial, std::uint32_t current_game)
	{
		auto parsed = json_parser(text).parse();
		if (!parsed.value && parsed.error == "string_too_large")
		{
			// Keep the file, key and structure limits. Only a VS caption may be discarded above the string limit.
			auto cards = json_parser(text, max_json_nodes, max_file_bytes, max_file_bytes).parse();
			if (cards.value && is(cards.value->find("type"), "vs_cards"))
			{
				for (auto& [key, side] : cards.value->fields)
					if (key == "left" || key == "right")
						for (auto& [name, field] : side.fields)
							if (name == "character" && field.kind == json_kind::string && field.text.size() > 4096)
								field.text.clear();
				std::size_t nodes = max_json_nodes;
				if (reads_back(*cards.value, nodes))
					parsed = std::move(cards);
			}
		}
		if (!parsed.value)
			return {{}, parsed.error};
		const auto& value = *parsed.value;
		command out;
		if (value.kind != json_kind::object || !is(value.find("schema"), schema_of(expected)) ||
			!is(value.find("sessionId"), expected.session_id) || !is(value.find("setId"), expected.set_id) ||
			!number(value.find("serial"), 1, max_safe_integer, out.serial) || out.serial != serial)
			return {{}, "bad_command_envelope"};
		const auto* type = value.find("type");
		std::string_view refusal;
		if (is(type, "continue_game"))
			refusal = read_continuation(value, expected, out, current_game);
		else if (is(type, "next_set"))
			refusal = read_next_set(value, expected, out);
		else if (is(type, "show_post_set"))
			refusal = read_post_set(value, out);
		else if (is(type, "choice_rejected") || is(type, "end_set"))
			refusal = read_end_reason(value, out, type);
		else if (is(type, "chat_overlay"))
			refusal = read_chat(value, out);
		else if (is(type, "stream_status"))
			refusal = read_stream(value, out);
		else if (is(type, "vs_cards"))
			refusal = read_cards(value, out);
		else if (is(type, "rank_stakes"))
			refusal = read_stakes(value, out);
		else
			return {{}, "unknown_command"};
		if (refusal.empty())
			return {std::move(out), {}};
		// A command that only changes what is shown, addressed as it must be, is not worth a set.
		if (out.kind != command_kind::chat_overlay && out.kind != command_kind::stream_status && out.kind != command_kind::vs_cards &&
			out.kind != command_kind::rank_stakes)
			return {{}, std::string(refusal)};
		command skipped;
		skipped.kind = out.kind;
		skipped.serial = out.serial;
		skipped.unusable = refusal;
		return {std::move(skipped), {}};
	}
} // namespace pbd::set_channel
