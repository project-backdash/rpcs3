#include "Emu/PBD/core/replay/pbd_replay_game_file.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_player_name.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/util/pbd_base64.h"

#include <algorithm>

namespace pbd::replay_game_file
{
	namespace
	{
		// A one-frame input segment needs ten values; the remaining budget holds the game and up to 32 round capsules.
		constexpr std::size_t max_nodes = max_inputs * 10 + 262144;
		// One record of facts per confirmed input, in base64.
		constexpr std::size_t sync_point_characters = pbd::lobby_set::sync_record_bytes / 3 * 4, max_sync_string_bytes = max_inputs * sync_point_characters;

		// match.players.<side>.name. A file plays the same with or without names, so a missing or odd one never refuses the file.
		std::array<std::string, 2> player_names(const json& match)
		{
			std::array<std::string, 2> out;
			const auto* players = match.find("players");
			if (!players)
				return out;
			for (const auto& [key, side] : {std::pair<std::string_view, std::size_t>{"left", 0}, {"right", 1}})
				if (const auto* player = players->find(key))
					out[side] = pbd::player_name::shown(player->find("name"));
			return out;
		}

		bool unqualified(const json& value, std::string_view name)
		{
			const auto* found = value.find(name);
			return found && found->kind == kind::boolean && !found->truth;
		}

		// Checks the file's identity (this reader's format, the one game executable, the capsule schema) and returns the
		// SHA-256 of the emulator that recorded it, which may be another build than this one (playback_refusal).
		std::optional<std::string> checked_identity(const json& root)
		{
			const auto& build = field(root, "build");
			if (!is(root, "format", "pbd-replay-v2") || integer(root, "version") != 2 || integer(root, "draftRevision") != 2 ||
				!is(build, "gameExecutableSha256", pbd::supported_game::executable_sha256) ||
				!names_start_schema(build, "capsuleSchema"))
				return std::nullopt;
			const auto& emulator = field(build, "emulatorSha256");
			hex<32>(emulator); // 64 lower-case hex digits, or the file is refused.
			return emulator.text;
		}
		round_point point(const json& value, std::uint32_t kind_value, std::uint32_t ordinal,
			std::uint32_t wins, const std::vector<input>& inputs, bool complete = false)
		{
			round_point out;
			out.kind = integer(value, "initializer");
			out.ordinal = integer(value, "nativeOrdinal", 31);
			out.counter = integer(value, "frameCounter");
			out.input_offset = integer(value, "inputOffset");
			out.segment = integer(value, "sourceSegment");
			out.generators = field(value, "generatorContext");
			if (complete)
			{
				const auto* found = value.find("carryOver");
				const json carry = found ? *found : json::object({});
				auto decoded = pbd::replay_carry::decode_game_values(carry);
				// The game plays from its own start, so a round without all of these values still plays.
				if (decoded.value && decoded.value->history && decoded.value->flow && decoded.value->records &&
					std::ranges::all_of(pbd::replay_carry::carried_fields, [&](auto name)
						{
							return carry.find(name) != nullptr;
						}))
					out.carry = std::move(*decoded.value);
			}
			if (out.kind != kind_value || out.ordinal != ordinal || out.input_offset >= inputs.size() ||
				inputs[out.input_offset].segment != out.segment || out.generators.kind != kind::object)
				throw std::invalid_argument("replay_round_position");
			const auto& scores = field(value, "scoreResult");
			if (scores.kind != kind::array || scores.items.size() != 2)
				throw std::invalid_argument("replay_round_score");
			for (std::size_t side = 0; side < 2; ++side)
			{
				const auto& pair = scores.items[side];
				if (pair.kind != kind::array || pair.items.size() != 2)
					throw std::invalid_argument("replay_round_score");
				out.result[side][0] = static_cast<std::int16_t>(integer(pair.items[0], wins - 1));
				out.result[side][1] = pair.items[1].kind == kind::number && pair.items[1].text == "-1" ? -1 :
				                                                                                         static_cast<std::int16_t>(integer(pair.items[1], 2));
			}
			return out;
		}

		// Each change gives both held words until the next change or the end of this segment.
		const char* read_segment(game& out, const json& segment)
		{
			const auto ticks = integer(segment, "ticks", static_cast<std::uint32_t>(max_inputs));
			const auto counter = integer(segment, "counter"), source = integer(segment, "sourceSegment");
			if (!ticks || integer(segment, "startTick") != out.inputs.size() || ticks > max_inputs - out.inputs.size() ||
				counter > ~0u - (ticks - 1))
				return "replay_input_ticks";
			const auto& changes = field(segment, "changes");
			if (changes.kind != kind::array || changes.items.empty() || changes.items.size() > ticks)
				return "replay_input_changes";
			input held{source, counter, {}};
			std::uint32_t next = 0;
			bool first = true;
			const auto append_until = [&](std::uint32_t end)
			{
				while (next < end)
				{
					held.counter = counter + next++;
					out.inputs.push_back(held);
				}
			};
			for (const auto& change : changes.items)
			{
				if (change.kind != kind::array || change.items.size() != 3)
					return "replay_input_change";
				const auto offset = integer(change.items[0], ticks - 1);
				if (first ? offset != 0 : offset <= next)
					return "replay_input_change_order";
				first = false;
				append_until(offset);
				held.words = {static_cast<std::uint16_t>(integer(change.items[1], 65535)), static_cast<std::uint16_t>(integer(change.items[2], 65535))};
			}
			append_until(ticks);
			return nullptr;
		}

		const char* read_inputs(game& out, const json& row, const json& timeline)
		{
			const auto& segments = field(row, "inputStream");
			if (segments.kind != kind::array || segments.items.empty() || segments.items.size() > max_inputs)
				return "replay_input_stream";
			for (const auto& segment : segments.items)
			{
				if (const auto* error = read_segment(out, segment))
					return error;
			}
			if (out.inputs.empty() || integer(timeline, "ticks") != out.inputs.size() ||
				integer(timeline, "endTick") != out.inputs.size())
				return "replay_timeline_ticks";
			return nullptr;
		}

		const char* read_sync(game& out, const json& row)
		{
			if (const auto* sync = row.find("syncFacts"))
			{
				const auto& data = field(*sync, "data");
				if (!is(*sync, "encoding", pbd::lobby_set::sync_encoding) || !is(*sync, "definition", pbd::lobby_set::sync_definition) ||
					data.kind != kind::string || data.text.size() != out.inputs.size() * sync_point_characters)
					return "replay_sync_format";
				for (std::size_t i = 0; i < out.inputs.size(); ++i)
				{
					auto native = sync_point(std::string_view(data.text).substr(sync_point_characters * i, sync_point_characters));
					if (native.segment != out.inputs[i].segment ||
						(!out.sync.empty() && (out.sync.back().boundary == ~0u || native.boundary != out.sync.back().boundary + 1)))
						return "replay_sync_order";
					out.sync.push_back(native);
				}
			}
			return nullptr;
		}

		const char* read_rounds(game& out, const json& rounds, std::uint32_t wins)
		{
			namespace match_kind = pbd::replay_memory::match_kind;
			for (const auto& cap : rounds.items)
			{
				round saved;
				saved.number = integer(cap, "round", 32);
				const bool complete = is(cap, "schema", "pbd-round-start-capsule-draft-2");
				if (!saved.number || (!complete && !is(cap, "schema", "pbd-round-start-capsule-draft-1")) ||
					!is(cap, "anchor", "before-native-round-initializer") || !unqualified(cap, "qualified"))
					return "replay_round_capsule";
				saved.ready = point(
					field(cap, "ready"), saved.number == 1 ? match_kind::first_round : match_kind::later_round, saved.number - 1, wins, out.inputs, complete);
				if (pbd::throw_break::retired_record(cap.find(pbd::throw_break::record_key)))
					return pbd::throw_break::retired_refusal;
				const auto throw_break = pbd::throw_break::read_record(cap.find(pbd::throw_break::record_key));
				if (!throw_break)
					return "replay_round_throw_break";
				if (complete || cap.find(pbd::throw_break::record_key))
					saved.throw_break = *throw_break;
				const auto& cleanup = field(cap, "cleanup");
				if (saved.number == 1)
				{
					if (cleanup.kind != kind::null)
						return "replay_first_round_cleanup";
				}
				else
				{
					saved.cleanup = point(cleanup, match_kind::round_cleanup, saved.number - 1, wins, out.inputs, complete);
					if (saved.cleanup->input_offset >= saved.ready.input_offset)
						return "replay_round_cleanup_order";
				}
				if (!out.rounds.empty() && (saved.number <= out.rounds.back().number ||
											   saved.ready.input_offset <= out.rounds.back().ready.input_offset))
					return "replay_round_order";
				out.rounds.push_back(std::move(saved));
			}
			return nullptr;
		}

		// Whether a game's start record holds all the game before it left; only later games require it.
		bool carries_previous_game(const json& capsule)
		{
			const auto* carry = capsule.find("carryOver");
			return carry && std::ranges::all_of(pbd::replay_carry::carried_fields, [&](std::string_view name)
								{
									return carry->find(name) != nullptr;
								});
		}
	} // namespace

	pbd::lobby_set::sync_facts sync_point(std::string_view text)
	{
		std::array<std::uint8_t, pbd::lobby_set::sync_record_bytes> bytes{};
		static_assert(pbd::lobby_set::sync_record_bytes % 3 == 0);
		if (text.size() != sync_point_characters)
			throw std::invalid_argument("replay_sync_length");
		auto at = bytes.begin();
		if (!pbd::base64::read(text, pbd::base64::alphabet::url, [&](std::uint8_t byte)
				{
					*at++ = byte;
				}))
			throw std::invalid_argument("replay_sync_encoding");
		auto out = pbd::lobby_set::read_sync_record(bytes);
		out.verified = true;
		if ((out.scene != pbd::supported_game::scene::pre_vs_load && !pbd::supported_game::battle_scene(out.scene)) ||
			!possible(out) || (pbd::supported_game::battle_scene(out.scene) && out.mask != pbd::lobby_set::all_sync_regions))
			throw std::invalid_argument("replay_sync_values");
		return out;
	}

	pbd::json::result<game> parse(std::string_view text)
	{
		try
		{
			if (text.empty() || text.size() > max_file_bytes)
				return {{}, "replay_file_size"};
			auto parsed = pbd::json::json_parser(text, max_nodes, max_file_bytes, max_sync_string_bytes).parse();
			if (!parsed.value)
				return {{}, parsed.error};
			const auto& root = *parsed.value;
			auto emulator = checked_identity(root);
			if (!emulator)
				return {{}, "replay_file_format"};
			const auto& games = field(root, "games");
			if (games.kind != kind::array || games.items.size() != 1)
				return {{}, "independent_game_required"};
			const auto& row = games.items[0];
			game out;
			out.emulator = std::move(*emulator);
			out.number = integer(row, "number", 65535);
			out.capsule = field(row, "capsule");
			if (const auto* schema = out.capsule.find("schema"); schema && field(field(root, "build"), "capsuleSchema").text != schema->text)
				return {{}, "replay_capsule_schema"};
			const auto& match = field(row, "match");
			const auto& rounds = field(row, "roundCapsules");
			const auto& timeline = field(row, "timeline");
			if (!out.number || integer(match, "number") != out.number || !is(match, "endReason", "completed") ||
				!unqualified(match, "resultQualified") || !unqualified(out.capsule, "qualified") ||
				!unqualified(timeline, "qualified") || rounds.kind != kind::array || rounds.items.size() > 32)
				return {{}, "completed_game_required"};
			const auto& selection = field(out.capsule, "selection");
			const auto wins = integer(selection, "roundsToWin", 5);
			const auto& score = field(match, "score");
			const auto left = integer(score, "left", wins), right = integer(score, "right", wins);
			// A drawn last round takes both sides to the rounds a win needs: that game has no winner.
			const auto* winner = match.find("winner");
			const bool drawn = left == wins && right == wins && winner && winner->kind == kind::null;
			const bool won = (left == wins) != (right == wins) && is(match, "winner", left == wins ? "left" : "right");
			if (!wins || (!drawn && !won) || integer(match, "roundsToWin") != wins || integer(match, "stage") != integer(selection, "stage"))
				return {{}, "native_final_score_required"};
			out.final_score = {left, right};
			out.names = player_names(match);
			out.rank_screens = pbd::rank_stakes::read_values(out.capsule.find("rankScreens"));
			if (const auto* error = read_inputs(out, row, timeline))
				return {{}, error};
			if (const auto* error = read_sync(out, row))
				return {{}, error};
			if (const auto* error = read_rounds(out, rounds, wins))
				return {{}, error};
			return {std::move(out), {}};
		}
		catch (const std::exception& error)
		{
			return {{}, error.what()};
		}
	}

	std::string playback_refusal(const pbd::json::result<game>& parsed)
	{
		if (!parsed.value)
			return parsed.error;
		const auto& file = *parsed.value;
		if (file.sync.empty() || file.sync.size() != file.inputs.size())
			return "replay_sync_facts_required";
		if (file.number > 1 && !carries_previous_game(file.capsule))
			return "replay_previous_game_carry_required";
		return "";
	}

	round_position recorded_round(std::uint32_t captured, std::span<const std::uint32_t> starts, std::size_t offset)
	{
		round_position out;
		for (std::uint32_t i = 0; i < starts.size() && i < 32; ++i)
			if (((captured >> i) & 1) && starts[i] <= offset)
				out = {i + 1, starts[i]};
		return out;
	}
} // namespace pbd::replay_game_file
