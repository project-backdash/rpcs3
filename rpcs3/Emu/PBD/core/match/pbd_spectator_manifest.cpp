#include "Emu/PBD/core/match/pbd_spectator_manifest.h"

#include "Emu/PBD/core/match/pbd_paired_game_start.h"
#include "Emu/PBD/core/match/pbd_set_length.h"
#include "Emu/PBD/core/replay/pbd_replay_difference.h"
#include "Emu/PBD/core/replay/pbd_start_capsule.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <algorithm>
#include <charconv>
#include <utility>

namespace pbd::spectator
{
	using pbd::json::json_kind;
	using pbd::json::number32;

	bool unhex(std::string_view text, digest& out)
	{
		return pbd::json::parse_lower_hex(text, out) && std::any_of(out.begin(), out.end(), [](auto b)
															{
																return b != 0;
															});
	}

	std::string hex(const digest& bytes)
	{
		return pbd::json::lower_hex(bytes);
	}

	value native_round::json() const
	{
		return value::object({{"encoding", value::string("pbd-native-round-start-v1")}, {"pendingPhase", value::number(pending_phase)},
			{"roundOrdinal", value::number(ordinal)}, {"randomWords", value::array({value::number(random[0]), value::number(random[1])})}});
	}

	std::optional<native_round> read_native_round(const value& item)
	{
		native_round out;
		u32 left = 0, right = 0;
		const auto* words = item.find("randomWords");
		if (!pbd::json::is(item.find("encoding"), "pbd-native-round-start-v1") ||
			!number32(item.find("pendingPhase"), supported_game::battle_phase::round_call, supported_game::battle_phase::round_call, out.pending_phase) ||
			!number32(item.find("roundOrdinal"), 0, 8, out.ordinal) || !words || words->kind != json_kind::array || words->items.size() != 2 ||
			!number32(&words->items[0], 0, 65535, left) || !number32(&words->items[1], 0, 65535, right))
			return {};
		out.random = {static_cast<std::uint16_t>(left), static_cast<std::uint16_t>(right)};
		return out;
	}

	bool plausible(const picks& item)
	{
		return item.stage <= maximum_stage && item.left <= maximum_row && item.right <= maximum_row;
	}

	bool keeps(const pbd::rematch::load& load, const picks& item)
	{
		return pbd::rematch::matches(load, {{item.left, item.right}, item.stage});
	}

	bool read_picks(const value& root, std::optional<picks>& out)
	{
		const auto *stage = root.find("stageId"), *left = root.find("leftCharacterRow"), *right = root.find("rightCharacterRow");
		const auto absent = [](const value* item)
		{
			return !item || item->kind == json_kind::null;
		};
		if (absent(stage) && absent(left) && absent(right))
		{
			out.reset();
			return true;
		}
		picks found;
		if (!number32(stage, 0, maximum_stage, found.stage) || !number32(left, 0, maximum_row, found.left) ||
			!number32(right, 0, maximum_row, found.right))
			return false;
		out = found;
		return true;
	}

	namespace
	{
		// The parts of a manifest. Each returns its refusal, which is empty when the part was read.
		std::string session_invalid(std::string_view field)
		{
			return pbd::json::refused_field("spectator_session_invalid", field);
		}

		// Whose set this is and which files its games run on.
		std::string read_identity(const value& root, manifest& out)
		{
			const auto string = [&](const char* key, std::string& target, std::size_t maximum)
			{
				const auto* item = root.find(key);
				if (!item || item->kind != json_kind::string || item->text.empty() || item->text.size() > maximum)
					return false;
				target = item->text;
				return true;
			};
			if (!pbd::json::is(root.find("schema"), "pbd-spectator-session-1") &&
				!pbd::json::is(root.find("schema"), "pbd-spectator-session-2"))
				return session_invalid("schema");
			std::string generation;
			if (!string("generation", generation, 16))
				return session_invalid("generation");
			const auto* const generation_end = generation.data() + generation.size();
			const auto number = std::from_chars(generation.data(), generation_end, out.generation);
			if (number.ec != std::errc{} || number.ptr != generation_end || !out.generation || out.generation > pbd::json::max_safe_integer)
				return session_invalid("generation");
			const auto* binding = root.find("bindingDigest");
			if (!binding || binding->kind != json_kind::string || !unhex(binding->text, out.binding))
				return session_invalid("bindingDigest");
			if (!string("build", out.build, 128))
				return session_invalid("build");
			if (!string("compat", out.compat, 128))
				return session_invalid("compat");
			if (!string("titleId", out.title, 32) || out.title != pbd::supported_game::title_id)
				return session_invalid("titleId");
			for (const auto& [name, hash] : {std::pair{"emulatorSha256", &out.emulator}, std::pair{"checkpointSha256", &out.checkpoint},
					 std::pair{"recipeSha256", &out.recipe}})
				if (digest ignored{}; !string(name, *hash, 64) || !unhex(*hash, ignored))
					return session_invalid(name);
			if (!number32(root.find("seed"), 1, 0xffffffffu, out.seed))
				return session_invalid("seed");
			return {};
		}

		// The fighters, stage and looks, or that the players choose them in the game.
		std::string read_selection(const value& root, manifest& out)
		{
			std::optional<picks> fixed;
			if (!read_picks(root, fixed))
				return session_invalid("stageId, leftCharacterRow, rightCharacterRow");
			if (!number32(root.find("roundsPerGame"), pbd::set_length::rounds_per_game, pbd::set_length::rounds_per_game, out.rounds))
				return session_invalid("roundsPerGame");
			if (!pbd::json::is(root.find("syncEncoding"), pbd::lobby_set::sync_encoding))
				return session_invalid("syncEncoding");
			if (!pbd::json::is(root.find("syncDefinition"), pbd::lobby_set::sync_definition))
				return session_invalid("syncDefinition");
			const auto *left_look = root.find("leftLook"), *right_look = root.find("rightLook");
			const auto *left_table = root.find("leftLookTable"), *right_table = root.find("rightLookTable");
			out.custom_fields = left_look || right_look || left_table || right_table;
			if (fixed)
			{
				out.stage = fixed->stage;
				out.left = fixed->left;
				out.right = fixed->right;
				out.looks = {left_table ? std::nullopt : pbd::custom_wire::read_drawn(left_look, out.left),
					right_table ? std::nullopt : pbd::custom_wire::read_drawn(right_look, out.right)};
			}
			else
			{
				out.in_game = true;
				out.look_tables = {left_look ? std::vector<std::uint8_t>{} : pbd::custom_wire::table_field(left_table),
					right_look ? std::vector<std::uint8_t>{} : pbd::custom_wire::table_field(right_table)};
			}
			return {};
		}

		// How the players' games read their pads.
		std::string read_input_policy(const value& root, manifest& out)
		{
			if (const auto* applied = root.find("appliedEncoding"))
			{
				if (!pbd::json::is(applied, "pbd-applied-pad-v1"))
					return "spectator_applied_encoding_invalid";
				out.applied = true;
			}
			const auto* policy = root.find("inputPolicy");
			if (!policy)
				return out.applied ? "spectator_input_policy_missing" : std::string{};
			const auto invalid = [](std::string_view field)
			{
				return pbd::json::refused_field("spectator_input_policy_invalid", field);
			};
			// Only checked: the packets hold the words that the players' games used, whichever way each got its input delay.
			bool phase_delay = false;
			for (const auto& [name, flag] : {std::pair{"sessionStartSkip", &out.start_skip}, std::pair{"exitGate", &out.exit_gate},
					 std::pair{"phaseDelay", &phase_delay}, std::pair{"keyedDraws", &out.keyed_draws}})
				if (!pbd::json::boolean(policy->find(name), *flag))
					return invalid(name);
			if (!number32(policy->find("battleClockVersion"), 1, 2, out.battle_clock_version))
				return invalid("battleClockVersion");
			if (!number32(policy->find("menuHashMask"), 0, pbd::lobby_set::all_sync_regions, out.menu_hash_mask))
				return invalid("menuHashMask");
			out.policy_present = true;
			for (const auto& [name, flag] : {std::pair{"banJinpachi", &out.ban_jinpachi}, std::pair{"directStart", &out.direct_start}})
				if (const auto* item = policy->find(name); item && !pbd::json::boolean(item, *flag))
					return invalid(name);
			if (out.direct_start && out.in_game)
				return "spectator_direct_start_needs_fixed_picks";
			return {};
		}

		std::string capsule_invalid(std::string_view field)
		{
			return pbd::json::refused_field("spectator_capsule_invalid", field);
		}

		// Which game the capsule starts, and where in the players' own input the spectate joins it.
		std::string read_capsule_place(const value& capsule, manifest& out)
		{
			if (!number32(capsule.find("gameNumber"), 1, pbd::set_length::max_games, out.capsule_game))
				return capsule_invalid("gameNumber");
			if (!number32(capsule.find("sourceGame"), 1, 65535, out.watch_source_game))
				return capsule_invalid("sourceGame");
			if (!number32(capsule.find("firstFrame"), 0, 65535, out.watch_first_frame))
				return capsule_invalid("firstFrame");
			if (!number32(capsule.find("sourceBoundary"), 0, maximum_boundary, out.source_origin))
				return capsule_invalid("sourceBoundary");
			if (!number32(capsule.find("gameOrigin"), 0, out.source_origin, out.watch_game_origin))
				return capsule_invalid("gameOrigin");
			if (!number32(capsule.find("sourceSegment"), 0, pbd::lobby_set::max_sync_segment, out.source_segment))
				return capsule_invalid("sourceSegment");
			if (out.watch_first_frame > out.source_origin + 1 - out.watch_game_origin)
				return capsule_invalid("firstFrame");
			out.input_segment = out.source_segment;
			if (const auto* input = capsule.find("inputSegment"))
				if (!number32(input, 0, pbd::lobby_set::max_sync_segment, out.input_segment) ||
					(out.input_segment != out.source_segment && out.input_segment != out.source_segment + 1))
					return capsule_invalid("inputSegment");
			return {};
		}

		// The captured start itself must be of this set: its seed, its rules and its fighters' looks.
		std::string check_captured_start(const value& captured, manifest& out)
		{
			const auto mismatch = [](std::string_view field)
			{
				return pbd::json::refused_field("spectator_capsule_identity_mismatch", field);
			};
			u32 seed = 0, segment = 0;
			const auto *host = captured.find("hostContext"), *selection = captured.find("selection");
			if (!number32(captured.find("sessionSeed"), 1, 0xffffffffu, seed) || seed != out.seed)
				return mismatch("sessionSeed");
			if (const auto* base = captured.find("segmentBase"))
				if (!number32(base, 0, pbd::lobby_set::max_segment_base, out.segment_base))
					return capsule_invalid("segmentBase");
			if (!host || !number32(host->find("sourceSegment"), 0, pbd::lobby_set::max_sync_segment, segment) || segment != out.source_segment)
				return mismatch("hostContext.sourceSegment");
			bool allow = true;
			if (!selection || (selection->find("allowJinpachi") && !pbd::json::boolean(selection->find("allowJinpachi"), allow)) ||
				allow == out.ban_jinpachi)
				return mismatch("selection.allowJinpachi");
			const auto* rule = captured.find(pbd::throw_break::record_key);
			if (pbd::throw_break::retired_record(rule))
				return pbd::throw_break::retired_refusal;
			const auto throw_break = pbd::throw_break::read_record(rule);
			if (!throw_break)
				return capsule_invalid(pbd::throw_break::record_key);
			out.capsule_throw_break = *throw_break;
			const bool same_looks = out.in_game ? !out.custom_fields || pbd::custom_wire::capsule_matches_tables(captured, out.look_tables) :
			                                      pbd::custom_wire::capsule_matches(captured, {out.left, out.right}, out.looks);
			return same_looks ? std::string{} : "spectator_capsule_look_mismatch";
		}

		// Both players' records of the same start, which a manifest of the second version brings along.
		std::string read_paired_start(const value& paired, const value& capsule, const value& captured, manifest& out)
		{
			if (!pbd::session_mode::spectator_paired_start())
				return "spectator_paired_start_unavailable";
			const auto* recording = capsule.find("recordingEmulatorSha256");
			digest recording_hash{};
			if (!recording || recording->kind != json_kind::string || !unhex(recording->text, recording_hash))
				return pbd::paired_start::refused("recordingEmulatorSha256").refusal;
			const auto start = pbd::paired_start::read(paired, captured, out.capsule_game, out.source_origin, out.input_segment,
				out.watch_first_frame, recording->text);
			if (!start.first_facts)
				return start.refusal;
			out.pair_first = *start.first_facts;
			out.watch_paired = true;
			return {};
		}

		// The start of a later game to join the set at, when the spectate does not follow it from its first game.
		std::string read_start_capsule(const value& root, manifest& out)
		{
			const bool second_version = pbd::json::is(root.find("schema"), "pbd-spectator-session-2");
			const auto* capsule = root.find("capsuleStart");
			if (!capsule)
				return second_version ? "spectator_paired_start_required" : std::string{};
			if (!pbd::session_mode::spectator_capsule_start())
				return capsule_invalid("PBD_SPECTATOR_NATIVE_2");
			if (!out.applied)
				return capsule_invalid("appliedEncoding");
			const auto* captured = capsule->find("capsule");
			if (!captured || captured->kind != json_kind::object)
				return capsule_invalid("capsule");
			if (auto error = read_capsule_place(*capsule, out); !error.empty())
				return error;
			if (auto error = check_captured_start(*captured, out); !error.empty())
				return error;
			const auto* paired = capsule->find("pairedStart");
			if (second_version != (paired != nullptr))
				return "spectator_paired_start_required";
			if (paired)
				if (auto error = read_paired_start(*paired, *capsule, *captured, out); !error.empty())
					return error;
			out.start_capsule = pbd::json::serialize(*captured);
			return {};
		}
	} // namespace

	pbd::json::result<manifest> read_manifest(const std::filesystem::path& directory)
	{
		const auto text = pbd::json::read_text(directory / "spectator-session.json");
		if (!text.value)
			return {{}, text.error};
		const auto parsed = pbd::json::json_parser(*text.value, pbd::start_capsule::max_nodes, pbd::json::max_file_bytes, pbd::json::max_file_bytes).parse();
		if (!parsed.value)
			return {{}, parsed.error};
		manifest out;
		for (const auto read : {read_identity, read_selection, read_input_policy, read_start_capsule})
			if (auto error = read(*parsed.value, out); !error.empty())
				return {{}, std::move(error)};
		out.exact_hashes = pbd::replay_difference::exact_requested();
		return {std::move(out), {}};
	}
} // namespace pbd::spectator
