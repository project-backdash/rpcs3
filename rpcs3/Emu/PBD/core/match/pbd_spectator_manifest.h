#pragma once

// What a spectated set is, as the launcher writes it before the game starts (spectator-session.json): whose set, which
// files and fighters, how the players' games read their pads, and the start capsule of a later game to join at.

#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_rematch.h"
#include "Emu/PBD/core/match/pbd_sync_facts.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::spectator
{
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	using digest = std::array<std::uint8_t, 32>;
	using value = pbd::json::json_value;
	// The last input boundary a player's game can have.
	inline constexpr u32 maximum_boundary = 0xfffffffeu;

	// A digest in lower-case hex that is not all zeros.
	bool unhex(std::string_view text, digest& out);
	std::string hex(const digest& bytes);

	// The game's random words where a round starts, and which round it is.
	struct native_round
	{
		u32 pending_phase = supported_game::battle_phase::round_call, ordinal = 0;
		std::array<std::uint16_t, 2> random{};
		bool operator==(const native_round&) const = default;
		value json() const;
	};
	std::optional<native_round> read_native_round(const value& item);

	// The fighters' rows and the stage one game was played with, as the game applied them.
	struct picks
	{
		u32 stage = 0, left = 0, right = 0;
		bool operator==(const picks&) const = default;
	};
	inline constexpr u32 maximum_stage = pbd::supported_game::max_stage_id, maximum_row = pbd::supported_game::max_character_row;
	bool plausible(const picks& item);
	// Whether a game's picks keep what its Rematch load froze: all of them, except the row of a repick's chooser.
	bool keeps(const pbd::rematch::load& load, const picks& item);
	// The three pick fields of a manifest or a control: all numbers (picks), all null or left out (none), anything else invalid.
	bool read_picks(const value& root, std::optional<picks>& out);

	struct manifest
	{
		u64 generation = 0;
		// A fixed set binds one stage and two rows for every game. An in-game set (the players choose in the stock select)
		// binds none: each game's picks come from the game being replayed, read at its first intro.
		u32 seed = 0, stage = 0, left = 0, right = 0, rounds = 0;
		bool in_game = false;
		pbd::custom_wire::pair looks;
		std::array<std::vector<std::uint8_t>, 2> look_tables;
		bool custom_fields = false;
		std::string build, compat, title, emulator, checkpoint, recipe;
		digest binding{};
		bool applied = false, policy_present = false, start_skip = true, exit_gate = true, keyed_draws = false;
		bool ban_jinpachi = false, direct_start = false;
		u32 capsule_game = 0, watch_source_game = 0, watch_first_frame = 0, source_origin = 0, source_segment = 0, watch_game_origin = 0;
		u32 input_segment = 0, segment_base = 0;
		u32 session_segment() const
		{
			return segment_base + source_segment;
		}
		std::string start_capsule;
		bool watch_paired = false;
		// The spectate ends at any difference from the players' game. Without it, one that joined a later game plays on.
		bool exact_hashes = false;
		std::array<std::uint8_t, pbd::lobby_set::sync_record_bytes> pair_first{};
		u32 battle_clock_version = 2, menu_hash_mask = 0;
		// The throw break rule the capsule's game started with: none in a capsule without it. Every
		// other game names its own as it begins.
		pbd::throw_break::lookahead_setting capsule_throw_break;
		picks fixed() const
		{
			return {stage, left, right};
		}
	};
	// The set in `directory`. An error is a refusal and, where one covers several fields, the first field that failed.
	pbd::json::result<manifest> read_manifest(const std::filesystem::path& directory);
} // namespace pbd::spectator
