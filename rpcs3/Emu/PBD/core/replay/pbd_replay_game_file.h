#pragma once
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/match/pbd_sync_facts.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_types.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Decode a completed single-game recording; decoding alone does not establish playback correctness.
namespace pbd::replay_game_file
{
	using json = pbd::json::json_value;
	using kind = pbd::json::json_kind;
	inline constexpr std::size_t max_inputs = 100000;
	inline constexpr std::size_t max_file_bytes = 16 * 1024 * 1024; // 64 times the common limit of pbd_json_reader.h, the most its parser takes.
	struct input
	{
		std::uint32_t segment = 0, counter = 0;
		std::array<std::uint16_t, 2> words{};
	};
	struct round_point
	{
		std::uint32_t kind = 0, ordinal = 0, counter = 0, input_offset = 0, segment = 0;
		std::array<std::array<std::int16_t, 2>, 2> result{};
		json generators;
		std::optional<pbd::replay_carry::game_values> carry;
	};
	struct round
	{
		std::uint32_t number = 0;
		round_point ready;
		std::optional<round_point> cleanup;
		// The throw break rule from this round's first input on. Nothing when an incomplete round does not name it: the setting
		// before the round stays.
		std::optional<pbd::throw_break::lookahead_setting> throw_break;
	};
	struct game
	{
		std::uint32_t number = 0;
		std::array<std::uint32_t, 2> final_score{};
		std::string emulator; // The SHA-256 of the emulator that recorded the file, in lower-case hex.
		json capsule;
		std::vector<input> inputs;
		std::vector<round> rounds;
		std::vector<pbd::lobby_set::sync_facts> sync;
		// The players' names as the recording saved them (match.players), left and right, which the replayed game draws under
		// the life bars. Display only: empty where the file names nobody.
		std::array<std::string, 2> names;
		// The values the stock Ranked screens were written with (capsule.rankScreens, pbd::rank_stakes::values_json).
		// Display only: none where the file names none or names them in another form.
		std::optional<pbd::rank_stakes::game_values> rank_screens;
	};

	inline const json& field(const json& value, std::string_view name)
	{
		const auto* found = value.find(name);
		if (!found)
			throw std::invalid_argument("file_missing_field");
		return *found;
	}
	inline std::uint32_t integer(const json& value, std::uint32_t maximum = ~0u)
	{
		std::uint32_t out = 0;
		if (!pbd::json::number32(&value, 0, maximum, out))
			throw std::invalid_argument("file_integer");
		return out;
	}
	inline std::uint32_t integer(const json& value, std::string_view name, std::uint32_t maximum = ~0u)
	{
		return integer(field(value, name), maximum);
	}
	// The N bytes a string of exactly 2N lowercase hex digits spells (pbd_json.h parse_lower_hex).
	template <std::size_t N>
	std::array<std::uint8_t, N> hex(const json& value)
	{
		std::array<std::uint8_t, N> out{};
		if (value.kind != kind::string || !pbd::json::parse_lower_hex(value.text, out))
			throw std::invalid_argument("file_hex");
		return out;
	}
	inline bool is(const json& value, std::string_view name, std::string_view expected)
	{
		return pbd::json::is(value.find(name), expected);
	}
	// Whether `name` holds one of the schemas a game start may have: the stock rules, the throw break rule, or own costumes.
	inline bool names_start_schema(const json& value, std::string_view name)
	{
		return is(value, name, pbd::throw_break::capsule_schema_stock) || is(value, name, pbd::throw_break::capsule_schema_rule) ||
		       is(value, name, pbd::custom_wire::capsule_schema);
	}
	pbd::lobby_set::sync_facts sync_point(std::string_view text);
	pbd::json::result<game> parse(std::string_view text);
	// Every recording needs per-frame checks and a later game's carried start, regardless of the recording build.
	std::string playback_refusal(const pbd::json::result<game>& parsed);

	// Where an input offset falls among a game's captured rounds: the round and its first input.
	struct round_position
	{
		std::uint32_t round = 0, start = 0;
	};
	round_position recorded_round(std::uint32_t captured, std::span<const std::uint32_t> starts, std::size_t offset);
} // namespace pbd::replay_game_file
