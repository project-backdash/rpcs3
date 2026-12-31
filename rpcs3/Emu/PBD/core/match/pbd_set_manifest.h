#pragma once

#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What a set is, as the launcher's set-session.json says it. The files carry host metadata, never guest memory, and a
// malformed one never changes match rules.
namespace pbd::set_channel
{
	// Set files are read with the bounded JSON reader, whose file limit is the channel's.
	using namespace pbd::json;

	// Contract 1 fixes fighters and stage before the game; contract 2 adds the stock selection. Events and commands
	// carry the manifest's schema.
	inline constexpr std::string_view schema = "pbd-set-contract-1";
	inline constexpr std::string_view schema_in_game = "pbd-set-contract-2";
	// Native bounds of an applied pick.
	using supported_game::max_character_row;
	using supported_game::max_stage_id;
	// The in-game select's countdowns, in whole seconds of boundaries.
	inline constexpr std::uint32_t min_selection_seconds = 5, max_selection_seconds = 99;
	// The highest rank a fighter may carry: the game's ranks run from 0 to 36.
	inline constexpr std::uint32_t max_rank = 36;

	enum class side
	{
		left,
		right
	};
	// The PLAYER DATA bar's games won and lost, each 0..99999.
	using game_record = pbd::game_profile::record;
	// One entry of an in-game fighter's record table: a character's rows in the game's table and that character's record.
	struct record_group
	{
		std::vector<std::uint32_t> rows;
		game_record record;
	};
	inline constexpr std::size_t max_record_groups = 64;

	// A side's rank group. No character means the player picks in the stock select; the records are display only.
	struct rank_group
	{
		std::vector<std::uint32_t> rows;
		std::uint32_t rank = 0;
	};
	struct fighter
	{
		std::string member_id;
		std::string name;
		std::string character_id;
		std::uint32_t row = 0;
		std::uint32_t rank = 0;
		std::optional<std::vector<rank_group>> ranks;
		std::optional<game_record> record;
		std::optional<std::vector<record_group>> records;
		std::optional<pbd::custom_wire::drawn> look;
		std::vector<std::uint8_t> look_table;
		bool custom_fields = false;
	};
	struct score
	{
		std::uint32_t left = 0;
		std::uint32_t right = 0;
	};
	// fixed: agreed fighters and stage are entered before the first fight. in_game: both players pick in the stock
	// select, and each countdown ends with the local player's own press.
	enum class selection_mode
	{
		fixed,
		in_game
	};
	struct selection_rules
	{
		selection_mode mode = selection_mode::fixed;
		std::uint32_t character_seconds = 0, stage_seconds = 0;
	};
	struct manifest
	{
		std::string session_id, set_id, match_id;
		side local_side = side::left;
		fighter left, right;
		std::uint32_t game_number = 0, stage_id = 0, first_to_games = 0, rounds_per_game = 0;
		score games;
		bool publish_confirmed_inputs = false;
		bool rank_profiles = false;
		bool allow_jinpachi = false;
		std::uint32_t contract = 1;
		selection_rules selection;
		// Display-only optional fields that were present but invalid, by name ("left.record"): read as left out, never a
		// refusal, since a refused manifest would end the set. The set's start logs them.
		std::vector<std::string> ignored;
	};
	// The names of this build, which a manifest must repeat.
	struct running_build
	{
		std::string build, compat;
	};

	inline bool in_game(const manifest& m)
	{
		return m.selection.mode == selection_mode::in_game;
	}
	inline std::string_view schema_of(const manifest& m)
	{
		return m.contract == 2 ? schema_in_game : schema;
	}

	// One side's record fields: "record" for a fixed fighter, "records" for one who picks in the game's select (the other key is
	// not read). Left out or null is none; an invalid one is none as well and is named in `ignored` as `name` plus the key.
	void read_records(const json_value& side_value, std::string_view name, bool in_game_selection, std::optional<game_record>& record,
		std::optional<std::vector<record_group>>& table, std::vector<std::string>& ignored);
	// Display-only rank groups cover all costumes of a verified character. Duplicate rows or invalid ranks discard the table.
	std::optional<std::vector<rank_group>> read_rank_table(const json_value* value);
	// An in-game fighter carries no character: "character" is null or left out, and anything else is refused, because a fixed
	// character in an in-game set would never be entered.
	bool parse_fighter(const json_value* value, fighter& out, bool in_game_selection = false);
	// The in-game stage rule names who picks in the stock stage select: always the Right side, whose record opens it (the game's
	// VS rule).
	bool is_in_game_stage(const json_value* value);
	bool parse_score(const json_value* value, std::uint32_t max, score& out);
	result<manifest> parse_manifest(std::string_view text, const running_build& running);
	result<manifest> read_manifest(const std::filesystem::path& directory, const running_build& running);

	// What the game that is asked to play a set found out about itself.
	struct set_start
	{
		// A synchronized peer session with its seed, checked settings, the shared in-game menu and nothing else in charge.
		bool session_ready = false;
		std::uint32_t peer_role = 0;
		bool emulator_matches = false;
		// Whether the launch asked for the automatic pre-selection. A warm game had no set to ask for at its launch.
		std::optional<bool> preselect;
	};
	struct set_refusal
	{
		const char* code;    // for the launcher
		const char* message; // for the launcher
		const char* stop;    // why the session ends
	};
	// Decides whether the game may play the set, before the set changes anything.
	std::optional<set_refusal> refuse_start(const manifest& set, const set_start& game) noexcept;
} // namespace pbd::set_channel
