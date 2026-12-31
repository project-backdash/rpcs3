#include "Emu/PBD/core/match/pbd_set_manifest.h"

#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/core/match/pbd_player_name.h"
#include "Emu/PBD/core/match/pbd_set_length.h"

#include <algorithm>
#include <array>
#include <utility>

namespace pbd::set_channel
{
	namespace
	{
		// A "record": {"wins":<n>,"losses":<n>}, each 0..99999; anything else is none.
		std::optional<game_record> read_record(const json_value* value)
		{
			game_record out;
			if (!value || value->kind != json_kind::object || !number32(value->find("wins"), 0, pbd::game_profile::record_max, out.wins) ||
				!number32(value->find("losses"), 0, pbd::game_profile::record_max, out.losses))
				return {};
			return out;
		}

		// A "records" table: [{"rows":[<row>,...],"wins":<n>,"losses":<n>},...], at most 64 entries, each row 0..84 and in one entry
		// only. Anything else is none.
		std::optional<std::vector<record_group>> read_record_table(const json_value* value)
		{
			if (!value || value->kind != json_kind::array || value->items.size() > max_record_groups)
				return {};
			std::vector<record_group> out;
			std::array<bool, max_character_row + 1> taken{};
			for (const auto& item : value->items)
			{
				const auto record = read_record(&item);
				const auto* rows = record ? item.find("rows") : nullptr;
				if (!rows || rows->kind != json_kind::array || rows->items.empty())
					return {};
				record_group group{{}, *record};
				for (const auto& row : rows->items)
				{
					std::uint32_t at = 0;
					if (!number32(&row, 0, max_character_row, at) || taken[at])
						return {};
					taken[at] = true;
					group.rows.push_back(at);
				}
				out.push_back(std::move(group));
			}
			return out;
		}

		// Contract 2's "selection" object. A malformed or unknown mode refuses the manifest; a fixed set needs nothing more.
		bool parse_selection(const json_value* value, selection_rules& out)
		{
			if (!value || value->kind != json_kind::object)
				return false;
			if (is(value->find("mode"), "fixed"))
			{
				out = {};
				return true;
			}
			if (!is(value->find("mode"), "in_game"))
				return false;
			out.mode = selection_mode::in_game;
			return number32(value->find("characterSeconds"), min_selection_seconds, max_selection_seconds, out.character_seconds) &&
			       number32(value->find("stageSeconds"), min_selection_seconds, max_selection_seconds, out.stage_seconds);
		}

		// The parts of the set's manifest. Each returns its refusal, or nothing.
		std::string_view read_identity(const json_value& value, manifest& out)
		{
			for (const auto name : {"sessionId", "setId", "matchId", "localMemberId"})
				if (!identifier(value.find(name)))
					return "bad_identity";
			out.session_id = value.find("sessionId")->text;
			out.set_id = value.find("setId")->text;
			out.match_id = value.find("matchId")->text;
			if (is(value.find("localSide"), "left"))
				out.local_side = side::left;
			else if (is(value.find("localSide"), "right"))
				out.local_side = side::right;
			else
				return "bad_side";
			return {};
		}

		std::string_view read_fighters(const json_value& value, manifest& out)
		{
			const bool chosen_in_game = in_game(out);
			if (!parse_fighter(value.find("left"), out.left, chosen_in_game) || !parse_fighter(value.find("right"), out.right, chosen_in_game))
				return "bad_fighters";
			const auto& local = out.local_side == side::left ? out.left : out.right;
			if (out.left.member_id == out.right.member_id || !is(value.find("localMemberId"), local.member_id))
				return "bad_fighters";
			const auto* profiles = value.find("rankProfiles");
			out.rank_profiles = profiles && profiles->kind == json_kind::boolean && profiles->truth;
			for (const auto& [key, player] : {std::pair{"left", &out.left}, std::pair{"right", &out.right}})
				if (value.find(key)->find("ranks") && !player->ranks)
					out.ignored.push_back(std::string(key) + ".ranks");
			read_records(*value.find("left"), "left", chosen_in_game, out.left.record, out.left.records, out.ignored);
			read_records(*value.find("right"), "right", chosen_in_game, out.right.record, out.right.records, out.ignored);
			return {};
		}

		bool read_stage(const json_value* stage, manifest& out)
		{
			if (in_game(out))
				return is_in_game_stage(stage);
			return stage && is(stage->find("rule"), "fixed") && number32(stage->find("id"), 0, max_stage_id, out.stage_id);
		}

		std::string_view read_rules(const json_value* rules, manifest& out)
		{
			if (!rules || !number32(rules->find("firstToGames"), 1, set_length::max_first_to, out.first_to_games) ||
				!number32(rules->find("roundsPerGame"), set_length::rounds_per_game, set_length::rounds_per_game, out.rounds_per_game))
				return "bad_rules";
			if (const auto* allow = rules->find("allowJinpachi"); allow && !boolean(allow, out.allow_jinpachi))
				return "bad_rules";
			const bool jinpachi_plays = !in_game(out) && std::max(out.left.row, out.right.row) >= character_rule::first_jinpachi_row;
			return jinpachi_plays && !out.allow_jinpachi ? "banned_fighter" : "";
		}
	} // namespace

	void read_records(const json_value& side_value, std::string_view name, bool in_game_selection, std::optional<game_record>& record,
		std::optional<std::vector<record_group>>& table, std::vector<std::string>& ignored)
	{
		const std::string_view key = in_game_selection ? "records" : "record";
		const auto* given = side_value.find(key);
		if (!given || given->kind == json_kind::null)
			return;
		if (in_game_selection)
			table = read_record_table(given);
		else
			record = read_record(given);
		if (in_game_selection ? !table : !record)
			ignored.push_back(std::string(name) + "." + std::string(key));
	}

	std::optional<std::vector<rank_group>> read_rank_table(const json_value* value)
	{
		if (!value || value->kind != json_kind::array || value->items.size() > max_record_groups)
			return {};
		std::array<bool, max_character_row + 1> taken{};
		std::vector<rank_group> out;
		for (const auto& item : value->items)
		{
			rank_group group;
			const auto* rows = item.find("rows");
			if (!number32(item.find("rank"), 0, max_rank, group.rank) || !rows || rows->kind != json_kind::array || rows->items.empty() ||
				rows->items.size() > taken.size())
				return {};
			for (const auto& row : rows->items)
			{
				std::uint32_t at = 0;
				if (!number32(&row, 0, max_character_row, at) || taken[at])
					return {};
				taken[at] = true;
				group.rows.push_back(at);
			}
			out.push_back(std::move(group));
		}
		return out;
	}

	bool parse_fighter(const json_value* value, fighter& out, bool in_game_selection)
	{
		if (!value || value->kind != json_kind::object || !identifier(value->find("memberId")) || !pbd::player_name::allowed(value->find("name")))
			return false;
		const auto* character = value->find("character");
		out.member_id = value->find("memberId")->text;
		out.name = value->find("name")->text;
		// "rank" is optional (left out or null outside Ranked); a present one must be a rank the game has.
		out.rank = 0;
		if (const auto* rank = value->find("rank"); rank && rank->kind != json_kind::null && !number32(rank, 0, max_rank, out.rank))
			return false;
		if (const auto* ranks = value->find("ranks"))
			out.ranks = read_rank_table(ranks);
		if (in_game_selection)
		{
			out.custom_fields = value->find("lookTable") || value->find("look");
			out.look_table = value->find("look") ? std::vector<std::uint8_t>{} : pbd::custom_wire::table_field(value->find("lookTable"));
			return !character || character->kind == json_kind::null;
		}
		if (!character || character->kind != json_kind::object || !plain_text(character->find("id"), 1, 64) ||
			!number32(character->find("row"), 0, max_character_row, out.row))
			return false;
		out.character_id = character->find("id")->text;
		out.custom_fields = value->find("look") || value->find("lookTable");
		out.look = value->find("lookTable") ? std::nullopt : pbd::custom_wire::read_drawn(value->find("look"), out.row);
		return std::all_of(out.character_id.begin(), out.character_id.end(), [](unsigned char c)
			{
				return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
			});
	}

	bool is_in_game_stage(const json_value* value)
	{
		return value && value->kind == json_kind::object && is(value->find("rule"), "in_game") && !value->find("id") &&
		       is(value->find("picker"), "right");
	}

	bool parse_score(const json_value* value, std::uint32_t max, score& out)
	{
		return value && value->kind == json_kind::object && number32(value->find("left"), 0, max, out.left) &&
		       number32(value->find("right"), 0, max, out.right);
	}

	result<manifest> parse_manifest(std::string_view text, const running_build& running)
	{
		auto parsed = json_parser(text, max_json_nodes, max_file_bytes, max_file_bytes).parse();
		if (!parsed.value)
			return {{}, parsed.error};
		const auto& value = *parsed.value;
		if (value.kind != json_kind::object)
			return {{}, "bad_schema"};
		manifest out;
		if (is(value.find("schema"), schema))
			out.contract = 1;
		else if (is(value.find("schema"), schema_in_game))
			out.contract = 2;
		else
			return {{}, "bad_schema"};
		// Contract 1 is always a fixed set. Contract 2 names its selection explicitly.
		if (out.contract == 2 && !parse_selection(value.find("selection"), out.selection))
			return {{}, "bad_selection"};
		if (const auto refusal = read_identity(value, out); !refusal.empty())
			return {{}, std::string(refusal)};
		if (const auto refusal = read_fighters(value, out); !refusal.empty())
			return {{}, std::string(refusal)};
		if (!read_stage(value.find("stage"), out))
			return {{}, "bad_stage"};
		if (const auto refusal = read_rules(value.find("rules"), out); !refusal.empty())
			return {{}, std::string(refusal)};
		if (!parse_score(value.find("score"), out.first_to_games - 1, out.games) ||
			!number32(value.find("gameNumber"), 1, set_length::max_games, out.game_number) || out.game_number != out.games.left + out.games.right + 1)
			return {{}, "bad_score"};
		if (!is(value.find("build"), running.build) || !is(value.find("compat"), running.compat) ||
			running.build.empty() || running.compat.empty())
			return {{}, "incompatible_build"};
		const auto* spectator = value.find("spectator");
		if (!spectator || !boolean(spectator->find("publishConfirmedInputs"), out.publish_confirmed_inputs) ||
			!is(spectator->find("encoding"), "pbd-pad-v1"))
			return {{}, "bad_spectator"};
		return {std::move(out), {}};
	}

	result<manifest> read_manifest(const std::filesystem::path& directory, const running_build& running)
	{
		if (!directory.is_absolute())
			return {{}, "relative_channel"};
		auto text = read_text(directory / "set-session.json");
		if (!text.value)
			return {{}, text.error};
		return parse_manifest(*text.value, running);
	}

	std::optional<set_refusal> refuse_start(const manifest& set, const set_start& game) noexcept
	{
		if (!game.session_ready || game.peer_role != (set.local_side == side::left ? 0u : 1u))
			return set_refusal{"lobby_session_unverified",
				"The lobby requires a synchronized peer session, verified game settings and one shared in-game menu.", "lobby_session_unverified"};
		if (!game.emulator_matches)
			return set_refusal{"emulator_build_mismatch", "The running emulator does not match the admitted lobby build.", "lobby_emulator_build_mismatch"};
		// The pre-selection needs both halves: the launcher's request and fixed picks to enter. One without the other refuses
		// at start rather than choosing a fighter for a player.
		const bool fixed_picks = !in_game(set);
		if (game.preselect.value_or(fixed_picks) == fixed_picks)
			return {};
		return fixed_picks ? set_refusal{"lobby_preselect_required", "A set with fixed fighters and stage needs the automatic pre-selection.", "lobby_preselect_required"} :
		                     set_refusal{"lobby_preselect_conflict", "The automatic pre-selection needs a set with fixed fighters and stage.", "lobby_preselect_conflict"};
	}
} // namespace pbd::set_channel
