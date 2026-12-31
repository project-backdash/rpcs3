#include "stdafx.h"
#include "pbd_replay_capsule_start.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"
#include "Emu/PBD/core/replay/pbd_start_capsule.h"
#include "Emu/PBD/core/util/pbd_bytes.h"

namespace pbd::replay_start
{
	namespace
	{
		using json = pbd::json::json_value;
		using kind = pbd::json::json_kind;
		using replay_game_file::field;
		using replay_game_file::hex;
		using replay_game_file::integer;
		using replay_game_file::is;

		// Each step takes one part of a start and returns why the start is refused, or null. A value that is missing or out of
		// range throws instead.

		const char* read_players(const json& cap, capsule_start& out)
		{
			const auto* players = cap.find("players");
			if (!players)
				return nullptr;
			if (players->kind != kind::array || players->items.size() != 2)
				return "capsule_start_players";
			for (std::size_t side = 0; side < out.ranks.size(); ++side)
			{
				const auto& player = players->items[side];
				if (const auto* rank = player.find("rank"); rank && !pbd::json::number32(rank, 0, 36, out.ranks[side]))
					return "capsule_start_ranks";
				// Display only: a missing or invalid pair reads as none, never a refusal, and the bar shows zeros.
				pbd::game_profile::record shown;
				if (pbd::json::number32(player.find("wins"), 0, pbd::game_profile::record_max, shown.wins) &&
					pbd::json::number32(player.find("losses"), 0, pbd::game_profile::record_max, shown.losses))
					out.records[side] = shown;
			}
			return nullptr;
		}

		// The schema says whether the game ran the rule, so a build without the rule refuses such a game, and the record's
		// version which rule ran.
		const char* read_throw_break(const json& cap, capsule_start& out)
		{
			const auto* record = cap.find(pbd::throw_break::record_key);
			if (pbd::throw_break::retired_record(record))
				return pbd::throw_break::retired_refusal;
			const auto read = pbd::throw_break::read_record(record);
			if (!read || (!is(cap, "schema", pbd::custom_wire::capsule_schema) && !is(cap, "schema", pbd::throw_break::capsule_schema(*read))))
				return "capsule_start_throw_break";
			out.throw_break = *read;
			return nullptr;
		}

		// The costumes the fighters wore, which belong to the rows of the selection.
		const char* read_looks(const json& cap, capsule_start& out)
		{
			if (const auto* players = cap.find("players"))
				for (std::size_t side = 0; side < 2; ++side)
					if (const auto* value = players->items[side].find("look"))
					{
						out.looks[side] = pbd::custom_wire::read_drawn(value, side ? out.right : out.left);
						if (!out.looks[side])
							return "capsule_start_look";
					}
			const bool worn = out.looks[0] || out.looks[1];
			if (is(cap, "schema", pbd::custom_wire::capsule_schema) != worn)
				return "capsule_start_look_schema";
			return worn && !pbd::custom_catalogue::current() ? "custom_catalogue_rejected" : nullptr;
		}

		const char* read_selection(const json& cap, capsule_start& out)
		{
			const auto& choice = field(cap, "selection");
			if (const auto* allow = choice.find("allowJinpachi"); allow && !pbd::json::boolean(allow, out.allow_jinpachi))
				return "capsule_start_selection";
			out.left = integer(choice, "leftRow", pbd::supported_game::max_character_row);
			out.right = integer(choice, "rightRow", pbd::supported_game::max_character_row);
			out.stage = integer(choice, "stage", pbd::supported_game::max_stage_id);
			if (const char* refusal = read_looks(cap, out))
				return refusal;
			const auto rule = out.allow_jinpachi ? character_rule::rule::stock : character_rule::rule::ban_jinpachi;
			const bool allowed = character_rule::row_available(rule, out.left) && character_rule::row_available(rule, out.right) &&
			                     stage_rule::loadable(out.stage);
			return allowed ? nullptr : "capsule_start_selection";
		}

		void read_host(const json& cap, capsule_start& out)
		{
			const auto& host = field(cap, "hostContext");
			// Seed arithmetic uses the original count. Only the live game's separate packed frame counter saturates.
			out.prior = integer(host, "matchReseedsBefore");
			out.mob_batches = integer(host, "mobBatchesBefore", 4096);
			out.counter = integer(host, "segmentCounter");
		}

		const char* read_carry(const json& carry, capsule_start& out)
		{
			auto decoded = replay_carry::decode_game_values(carry);
			if (!decoded.value)
				return "capsule_start_carry";
			out.carry = std::move(*decoded.value);
			const auto& handicaps = field(carry, "appliedHandicapPercent");
			if (handicaps.kind != kind::array || handicaps.items.size() != 2)
				return "capsule_start_handicaps";
			for (std::size_t side = 0; side < out.handicaps.size(); ++side)
			{
				out.handicaps[side] = integer(handicaps.items[side], 200);
				if (!out.handicaps[side])
					return "capsule_start_handicaps";
			}
			if (const auto* input = carry.find("nativeInputContext"))
			{
				if (!is(*input, "schema", "dr-native-keyread-clock-draft-1"))
					return "capsule_start_input_clock";
				out.input_counter = integer(*input, "counter");
				out.input_context = true;
			}
			const auto& producer = field(carry, "styleProducer");
			if (integer(carry, "nativeReplayFlag") || integer(producer, "nativeReplayFlag") ||
				integer(producer, "leftRow") != out.left || integer(producer, "rightRow") != out.right)
				return "capsule_start_style_producer";
			out.ordinal = integer(carry, "nativeOrdinal", 32);
			out.pre_ordinal = integer(producer, "nativeOrdinal", 32);
			return nullptr;
		}

		// The game's own words for the rules must say what the selection says.
		const char* read_rules(const json& cap, const json& carry, capsule_start& out)
		{
			const auto& choice = field(cap, "selection");
			const auto time = integer(choice, "roundTimeIndex", 4), rounds = integer(choice, "roundsToWin", 5);
			if (!rounds)
				return "capsule_start_selection";
			out.options = hex<13>(field(carry, "roundOptionBytesHex"));
			out.rounds_option = hex<1>(field(carry, "roundsOptionHex"));
			out.rules = hex<44>(field(carry, "gameRuleWordsHex"));
			const auto rule_word = [&](std::uint32_t address)
			{
				return pbd::bytes::be32(out.rules.data() + (address - game_address::game_rules));
			};
			if (rule_word(game_address::round_time_index) != time || rule_word(game_address::rounds_to_win) != rounds ||
				out.rounds_option[0] != rounds)
				return "capsule_start_rules";
			// The game derives the most rounds from rounds to win, which it holds to five, and can lower it during a game. The
			// mask has a bit for each of the two sides.
			const bool possible = rule_word(game_address::rounds_at_most) < 2 * game_address::max_rounds_to_win &&
			                      rule_word(game_address::human_mask) <= 3;
			return possible ? nullptr : "capsule_start_rules";
		}
	} // namespace

	pbd::json::json_value capsule_player(std::string id, std::string name, std::uint32_t fighter, std::uint32_t costume,
		std::uint32_t row, std::uint32_t rank, const std::optional<pbd::game_profile::record>& shown,
		const std::optional<pbd::custom_wire::drawn>& look)
	{
		auto entry = json::object({{"id", json::string(std::move(id))}, {"name", json::string(std::move(name))}, {"fighter", json::number(fighter)},
			{"costume", json::number(costume)}, {"row", json::number(row)}, {"rank", json::number(rank)}});
		if (shown)
		{
			entry.fields.emplace_back("wins", json::number(shown->wins));
			entry.fields.emplace_back("losses", json::number(shown->losses));
		}
		if (look)
			entry.fields.emplace_back("look", pbd::custom_wire::drawn_json(*look));
		return entry;
	}

	pbd::json::result<capsule_start> read_capsule_start(const pbd::json::json_value& cap, std::uint32_t seed, source from) noexcept
	{
		try
		{
			if (!seed || integer(cap, "sessionSeed") != seed || integer(cap, "initializer") != pbd::replay_memory::match_kind::versus_game ||
				!replay_game_file::names_start_schema(cap, "schema") || !is(cap, "anchor", "before-native-match-initializer"))
				return {{}, "capsule_start_identity"};
			capsule_start out;
			if (const char* refusal = read_players(cap, out))
				return {{}, refusal};
			out.placements = replay_notices::read(cap.find("placements"));
			// Discard an invalid display-only notice in a saved replay. Never pass partial counts to the overlay.
			if (from == source::external && cap.find("placements") && !out.placements)
				return {{}, "capsule_start_placements"};
			if (const char* refusal = read_throw_break(cap, out))
				return {{}, refusal};
			if (const char* refusal = read_selection(cap, out))
				return {{}, refusal};
			read_host(cap, out);
			const auto& carry = field(cap, "carryOver");
			if (const char* refusal = read_carry(carry, out))
				return {{}, refusal};
			if (const char* refusal = read_rules(cap, carry, out))
				return {{}, refusal};
			out.before_styles = std::make_unique<replay_restore::generators>(field(field(carry, "styleProducer"), "generatorContext"));
			out.before_match = std::make_unique<replay_restore::generators>(field(cap, "generatorContext"));
			return {std::move(out), {}};
		}
		catch (...)
		{
			return {{}, "capsule_start_invalid"};
		}
	}

	pbd::json::result<pbd::json::json_value> parse_capsule(std::string_view text)
	{
		if (text.empty() || text.size() > pbd::json::max_file_bytes)
			return {{}, "capsule_start_extent"};
		return pbd::json::json_parser(text, pbd::start_capsule::max_nodes, pbd::json::max_file_bytes, pbd::start_capsule::max_string_bytes).parse();
	}
} // namespace pbd::replay_start
