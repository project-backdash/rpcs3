#pragma once

// Practice settings between launches: profile.json and per-character recordings in the launcher's store. Values are
// clamped on read, so an edited file selects only what the menu could.

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/practice/pbd_practice_guard.h"
#include "Emu/PBD/core/practice/pbd_practice_input_delay.h"
#include "Emu/PBD/core/practice/pbd_practice_limits.h"
#include "Emu/PBD/core/practice/pbd_practice_wakeup.h"
#include "Emu/PBD/core/practice/pbd_practice_throw_escape.h"
#include "Emu/PBD/core/practice/pbd_dummy_move.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::practice_store
{
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;

	inline constexpr std::string_view profile_schema = "pbd-practice-profile-1";
	inline constexpr std::string_view recordings_schema = "pbd-practice-recordings-1";
	using pbd::practice::max_take_words;
	using pbd::practice::slot_count;
	using supported_game::character_count;
	using supported_game::max_character_row;
	inline constexpr u32 max_slot_name_bytes = 32;
	// Defense's Action Interval: its choices in menu order, which are also the saved numbers, and the frames between two
	// actions. Shuffle draws a new length between its two ends for every gap.
	struct action_interval
	{
		const char* name;
		const char* help;
		u32 shortest, longest;
	};
	inline constexpr std::array<action_interval, 4> action_intervals{{
		{"Short", "Six frames between actions.", 6, 6},
		{"Normal", "One second between actions.", 60, 60},
		{"Slow", "Two seconds between actions.", 120, 120},
		{"Shuffle", "A random gap of 0.5 to 2 seconds, so there is no rhythm to read.", 30, 120},
	}};
	inline constexpr u32 shuffle_interval = 3, default_interval = shuffle_interval, max_interval = static_cast<u32>(action_intervals.size() - 1);
	// Node and string budgets for the reader: a slot's words are 4,800 base64 characters at most.
	inline constexpr std::size_t max_nodes = 8192, max_string_bytes = 8192;

	// Restart Position as saved. Remembered is tied to one stage load, so it is saved as Centre.
	enum class restart_position : std::uint8_t
	{
		centre,
		left_wall,
		right_wall,
		foreground_wall,
		background_wall,
		random
	};
	inline constexpr std::array<std::string_view, 6> restart_names{"centre", "left_wall", "right_wall", "foreground_wall",
		"background_wall", "random"};

	// Offense's own dummy rows, live and saved. reaction is Action After a Hit or Block; a Moves reaction's moves are
	// dummy_rows::reactions.
	struct offense_rows
	{
		pbd::practice::movement::preset movement = pbd::practice::movement::preset::none;
		u32 wavedash_speed = pbd::practice::movement::default_wavedash_speed;
		pbd::practice::contact_reaction reaction;
		pbd::practice::contact_counted counted = pbd::practice::contact_counted::either;
		u32 times = pbd::practice::min_reaction_times;
		pbd::practice::wakeup_option wakeup = pbd::practice::wakeup_option::stand_up;
		pbd::practice::throw_escape_option throw_escape = pbd::practice::throw_escape_option::none;
		bool operator==(const offense_rows&) const = default;
	};
	// Defense's Movement Between Actions with its Wavedash Speed (crouch dashes a second), and how a wavedash or a dash loop
	// flows into each action.
	struct defense_rows
	{
		pbd::practice::movement::preset movement = pbd::practice::movement::preset::none;
		u32 wavedash_speed = pbd::practice::movement::default_wavedash_speed;
		pbd::practice::movement::wavedash_end wavedash_end = pbd::practice::movement::wavedash_end::crouch_dash;
		pbd::practice::movement::dash_end dash_end = pbd::practice::movement::dash_end::into_move;
		bool operator==(const defense_rows&) const = default;
	};
	struct dummy_rows
	{
		offense_rows offense;
		defense_rows defense;
		practice::dummy_move::settings reactions;
		bool operator==(const dummy_rows&) const = default;
	};
	using game_options = std::array<u32, pbd::practice::game_option_count>;
	inline game_options restorable_options(game_options options) noexcept
	{
		// Zero is an uninitialized Attack Data value; committing it hides the game's HUD.
		if (options[3] == 0)
			options[3] = 1;
		return options;
	}
	struct last_pick
	{
		u32 player_row = 0, dummy_row = 0, stage = 0;
		bool operator==(const last_pick&) const = default;
	};
	struct profile
	{
		pbd::practice::training_mode mode = pbd::practice::training_mode::offense;
		pbd::practice::display_settings displays;
		restart_position restart = restart_position::centre;
		// Restart Settings' Dummy Direction (Back) and Switch Positions, and Input Delay Frames (0 is Not Set).
		bool dummy_back = false, switch_positions = false;
		u32 input_delay = 0;
		std::optional<game_options> options;
		// Practice's own choices on top of two game options: Guard All's guard choice (Dummy Action) and Counter Hit's Random.
		pbd::practice::guard_option guard = pbd::practice::guard_option::game;
		bool counter_hit_random = false;
		// Keyed by the dummy's base character.
		std::map<u32, dummy_rows> dummies;
		std::optional<last_pick> pick;
		bool operator==(const profile&) const = default;
	};
	// One Dummy Action slot: the take's opponent-relative words and how playback uses them, and the moves chosen for it from
	// the move list (ids in the dummy's loaded list, ascending), which it plays instead while there are any.
	struct slot
	{
		std::vector<u16> words;
		u32 leading_neutral = 0, trailing_neutral = 0, stop_chord = 0;
		bool trim = true;
		std::string name;
		u32 frequency = 1;
		std::vector<u32> moves;
		bool operator==(const slot&) const = default;
	};
	struct recordings
	{
		u32 character = 0;
		u32 interval = default_interval;
		std::array<slot, slot_count> slots{};
		bool operator==(const recordings&) const = default;
	};

} // namespace pbd::practice_store
