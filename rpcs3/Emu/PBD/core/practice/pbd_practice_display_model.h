#pragma once

// Practice display data is owned by the emulation boundary. The renderer receives a coherent host-only copy and never reads
// pads or guest memory. Keeping this view separate from the menu file contract lets local Practice share its existing renderer.

#include "Emu/PBD/core/practice/pbd_dummy_move.h"
#include "Emu/PBD/core/practice/pbd_practice_limits.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_env.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "Emu/PBD/core/practice/pbd_movement_observation.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

namespace pbd::practice
{
	inline constexpr std::size_t history_size = 16;
	inline constexpr std::size_t max_prompts = 8;
	inline constexpr std::size_t max_pages = 8;
	inline constexpr std::uint16_t gameplay_mask = pad_bits::directions | pad_bits::digital2;
	// The Practice session raises the claim on the owner thread; pad reads on every guest thread and the window's input
	// read it, so the focus gate neutralizes both ports wherever the game reads them.
	struct input_state
	{
		std::atomic<bool> claim{false};
	};
	namespace detail
	{
		inline input_state input;
	}
	inline std::atomic<bool>& input_claim() noexcept
	{
		return detail::input.claim;
	}

	// Categories follow the rail order.
	// Recording setup lives inside Practice Settings (Training Mode: Defense).
	namespace categories
	{
		inline constexpr std::uint32_t practice_settings = 0, restart_settings = 1, display_settings = 2, move_list = 3,
									   character_selection = 4, stage_selection = 5, settings = 6, exit_practice = 7, count = 8;
	}
	static_assert(categories::count <= max_pages);

	// Practice Settings' training modes.
	enum class training_mode : std::uint8_t
	{
		offense,
		defense
	};

	// Practice Settings rows; every category ends with a Restore Defaults row that asks before resetting.
	namespace practice_rows
	{
		inline constexpr std::uint32_t mode = 0, first = 1, game_options = 5, wakeup = first + game_options, throw_escape = wakeup + 1,
									   movement = throw_escape + 1, wavedash_speed = movement + 1,
									   after_contact = wavedash_speed + 1, counted = after_contact + 1, times = counted + 1,
									   input_delay = times + 1, restore = input_delay + 1, count = restore + 1;
	}

	// What the dummy does after the counted hit or block: one movement input, one recorded Dummy Action, or a chosen
	// move started on its first free frame.
	enum class after_contact : std::uint8_t
	{
		none,
		movement,
		action,
		moves
	};
	inline constexpr std::uint32_t after_contact_kinds = 4;
	// The row's options: None, the plain inputs in reaction_input order, Select from Move List, then Recording, which opens
	// the recorded Dummy Actions as a list of their own.
	inline constexpr std::uint32_t reaction_first_input = 1,
								   reaction_moves_option = reaction_first_input + pbd::practice::movement::reaction_input_count,
								   reaction_recording_option = reaction_moves_option + 1, after_contact_options = reaction_recording_option + 1;

	struct contact_reaction
	{
		after_contact kind = after_contact::none;
		std::uint32_t slot = 0;                                                                            // the Dummy Action slot (0..7) when kind is action
		pbd::practice::movement::reaction_input input = pbd::practice::movement::reaction_input::backdash; // when kind is movement
		void slot_emptied(std::uint32_t at) noexcept
		{
			if (kind == after_contact::action && slot == at)
				*this = {};
		}

		friend constexpr bool operator==(const contact_reaction&, const contact_reaction&) = default;
	};
	// The reaction an option of the main list stands for. Recording's slot comes from its own list (slot 0 here).
	inline constexpr std::optional<contact_reaction> reaction_from_option(std::uint32_t option) noexcept
	{
		if (option >= after_contact_options)
			return std::nullopt;
		if (option == 0)
			return contact_reaction{};
		if (option < reaction_moves_option)
			return contact_reaction{after_contact::movement, 0, static_cast<pbd::practice::movement::reaction_input>(option - reaction_first_input)};
		return contact_reaction{option == reaction_moves_option ? after_contact::moves : after_contact::action};
	}
	// The main list's option for a reaction: the one it was chosen from.
	inline constexpr std::uint32_t reaction_option(const contact_reaction& value) noexcept
	{
		switch (value.kind)
		{
		case after_contact::none: return 0;
		case after_contact::movement:
			return reaction_first_input + (std::min)(static_cast<std::uint32_t>(value.input), pbd::practice::movement::reaction_input_count - 1);
		case after_contact::moves: return reaction_moves_option;
		case after_contact::action: return reaction_recording_option;
		}
		return 0;
	}

	inline constexpr std::uint32_t contact_counted_count = 3;
	inline constexpr std::string_view counted_name(contact_counted value) noexcept
	{
		return value == contact_counted::blocks ? "Blocks" : value == contact_counted::hits ? "Hits" :
		                                                                                      "Hits or Blocks";
	}
	// Each applied hit or block counts, including contacts inside a string. Once due, the reaction waits for recovery;
	// extra contacts extend that wait. A reaction, Restart, round start or changed setting starts the count again.
	struct reaction_counter
	{
		std::uint32_t seen = 0;
		bool due = false;
		void applied(bool hit, contact_counted counted, std::uint32_t times, std::uint32_t number = 1) noexcept
		{
			times = std::clamp(times, min_reaction_times, max_reaction_times);
			if (!due && counts(counted, hit))
			{
				seen += (std::min)(number, times - (std::min)(seen, times));
				due = seen >= times;
			}
		}
		bool ready() noexcept
		{
			if (!due)
				return false;
			reset();
			return true;
		}
		void reset() noexcept
		{
			seen = 0;
			due = false;
		}
	};

	// Restart Settings rows: the restart itself, where it puts both fighters, Remember Position, then what every restart
	// changes about that pair: the dummy's direction and Switch Positions.
	namespace restart_rows
	{
		inline constexpr std::uint32_t restart = 0, position = 1, remember = 2, dummy_direction = 3, switch_positions = 4, restore = 5,
									   count = 6;
	}

	// Display Settings rows; Training Overlay hides every display below at once.
	namespace display_rows
	{
		inline constexpr std::uint32_t training_overlay = 0, p1_history = 1, p2_history = 2, attack_info = 3, frame_data = 4, control_hints = 5,
									   movement_streaks = 6, restore = 7, count = 8;
	}
	// What the fight shows, live and saved.
	struct display_settings
	{
		// Off hides every other display at once and keeps each one's own choice (shown_displays).
		bool training_overlay = true;
		// Each side's command history: P1's at the left edge of the screen, P2's at the right.
		bool p1_history = true, p2_history = true;
		bool attack_info = true, frame_data = true;
		// The in-game control bar; menus always draw their own.
		bool control_hints = true;
		// The pop-up for a run of P1's wavedashes or backdash cancels once it ends.
		bool movement_streaks = true;
		friend constexpr bool operator==(const display_settings&, const display_settings&) = default;
	};
	// One Display Settings row: its setting, the setting's name in profile.json, the row's label and help, and the help of
	// its two choices, Display and Hide.
	struct display_row
	{
		bool display_settings::* setting;
		const char* saved_name;
		const char* label;
		const char* help;
		const char* shown;
		const char* hidden;
	};
	// In menu order, so a display_rows value is its row's place here.
	inline constexpr std::array<display_row, display_rows::restore> display_table{{
		{&display_settings::training_overlay, "trainingOverlay", "Training Overlay",
			"Show or hide the displays below during the fight. Recording and notices still show.",
			"Show the displays set below during the fight.",
			"Hide every display below. The game's displays still show."},
		{&display_settings::p1_history, "p1History", "P1 Command History",
			"Show P1's inputs at the left edge of the screen.",
			"Show P1's inputs at the left edge of the screen.",
			"Hide P1's command history."},
		{&display_settings::p2_history, "p2History", "P2 Command History",
			"Show P2's inputs at the right edge of the screen.",
			"Show P2's inputs at the right edge of the screen.",
			"Hide P2's command history."},
		{&display_settings::attack_info, "attackInfo", "Attack Info",
			"Show each side's last hit, its latest combo's hits and damage, and the session's damage during the fight.",
			"Show each side's last hit, its latest combo's hits and damage, and the session's damage during the fight. "
			"--- marks a value not read yet.",
			"Hide the Attack Info panels."},
		{&display_settings::frame_data, "frameData", "Frame Data",
			"Show each side's Startup and Frame Advantage, with the outcome for a launch, knockdown, wall hit or throw, "
			"and whether your attack punished one you blocked.",
			"Show each side's Startup and Frame Advantage during the fight, with the outcome for a launch, knockdown, wall hit or throw, "
			"and whether your attack punished one you blocked. --- marks a value not read yet.",
			"Hide the Frame Data panels."},
		{&display_settings::control_hints, "controlHints", "Control Hints",
			"Show the control bar at the bottom of the screen during the fight.",
			"Show the control bar at the bottom of the screen during the fight.",
			"Hide the control bar during the fight; menus still show theirs."},
		{&display_settings::movement_streaks, "movementStreaks", "Movement Streaks",
			"Grade each backdash cancel; after 3 or more wavedashes or cancels in a row, show how many and how fast.",
			"Grade each of your backdash cancels, and after 3 or more wavedashes or cancels in a row, show how fast.",
			"Hide the movement streak pop-up."},
	}};
	static_assert(display_table[display_rows::training_overlay].setting == &display_settings::training_overlay &&
				  display_table[display_rows::movement_streaks].setting == &display_settings::movement_streaks);

	enum class contact : std::uint8_t
	{
		unknown,
		hit,
		block
	};

	// A history row keeps the pad word as the game read it, so its arrows are the screen directions the stick was pushed:
	// forward is Left for a fighter on the right side. Replay and Analyze draw their columns the same way.
	struct command
	{
		std::uint16_t mask = 0;
		std::uint32_t frames = 0;
	};

	struct history
	{
		std::array<command, history_size> rows{};
		std::uint32_t count = 0;
	};

	// One fighter's attacks as the panels show them: fighters[0] holds what P1 did to P2, fighters[1] what P2 did to P1.
	struct feedback
	{
		// Unknown values show "---"; an animation cursor is never frame advantage.
		std::optional<std::uint32_t> damage;
		// Damage since the last restart. It starts at 0 on the first frame the health reader passes, so a 0 is a reading too.
		std::optional<std::uint32_t> total_damage;
		// The damaging hits and the damage of the latest combo (combo_tracker), like the stock combo counter: a hit after
		// the combo ended starts the count again.
		std::optional<std::uint32_t> hits;
		std::optional<std::uint32_t> combo_damage;
		std::optional<std::uint32_t> startup;
		std::optional<std::int32_t> on_block, on_hit, on_whiff;
		// What the latest contact led to when it has no plain advantage ("Launch", "KND", "Juggle", "Wall", "Throw"; empty
		// otherwise): pbd::practice::frames::label_text, a static string.
		std::string_view result_label;
		// The latest contact's hit level ("High", "Mid", "Low", "Special Mid", "Special Low", "Unblockable", "Throw"; empty
		// when not read): pbd::practice::frames::hit_level_text, a static string.
		std::string_view hit_level;
		contact outcome = contact::unknown;
		// The Frame Advantage text from both fighters' readiness, with the taken branch highlighted; empty when only a
		// plain value is known.
		std::string advantage_text;
		std::size_t advantage_marked_at = 0, advantage_marked_size = 0;
	};

	// The life bars store 16.16 values. Each damaging update rounds up independently.
	constexpr std::uint32_t damage_dealt(std::uint32_t before, std::uint32_t after) noexcept
	{
		return before > after ? 1 + ((before - after - 1) >> 16) : 0;
	}

	// One fighter's latest combo: hits and damage until the defender is back at rest, or a gap of combo_gap_frames
	// without a reading, capped at combo_cap_frames.
	inline constexpr std::uint32_t combo_gap_frames = 40, combo_rest_frames = 4, combo_cap_frames = 180;
	struct combo_tracker
	{
		bool active = false;
		std::uint32_t hits = 0, damage = 0, since_hit = 0;
		// Holds the totals after a ground hit, until the defender rests: more ground hits leave them as they are.
		bool floored = false;

		// One advancing frame: the damage the attacker dealt on it (0: none), the defender's rest reading, and whether the
		// defender had a way out before this contact. An actual block ends the run even without damage.
		void frame(std::uint32_t dealt, std::optional<bool> defender_rest, bool split = false) noexcept
		{
			if (split)
				active = floored = false;
			if (dealt)
			{
				if (!active)
					*this = {true};
				++hits;
				damage += dealt;
				since_hit = 0;
				return;
			}
			if (!active && !floored)
				return;
			++since_hit;
			if (since_hit > combo_cap_frames || (defender_rest ? *defender_rest && since_hit >= combo_rest_frames : since_hit > combo_gap_frames))
				active = floored = false;
		}
		// A hit on a fighter lying on the floor ends the combo and is no part of it. With no combo before it there is
		// nothing to show.
		void ground() noexcept
		{
			if (!active && !floored)
				hits = damage = 0;
			active = false;
			floored = true;
			since_hit = 0;
		}
		// Life the wall takes belongs to the hit that sent the defender there. It adds damage without another hit.
		void wall(std::uint32_t dealt) noexcept
		{
			if (active)
				damage += dealt;
		}
		void reset() noexcept
		{
			*this = {};
		}
	};

	// A value no reader has established prints as three dashes.
	inline constexpr std::string_view unknown_value = "---";

	// A panel line: label left, value right-aligned and never cut; a short label is used when the value is too wide.
	struct panel_line
	{
		std::string_view label;
		std::string value;
		std::size_t marked_at = 0, marked_size = 0;
		std::string_view short_label{};
		// The value is a frame advantage, drawn in the colour of its tone (advantage_tone_of).
		bool advantage = false;
	};
	inline constexpr std::size_t attack_info_lines = 6, frame_data_lines = 2;

	// Practice keeps one phase pending throughout a fight, a phase the game allows a pause in. Require the round's play scene
	// too: loading already uses that phase before the arena exists. Other modes, scenes and phases hide the panels.
	inline bool practice_fight(std::uint32_t mode, std::uint32_t scene, std::uint32_t pending) noexcept
	{
		namespace game = pbd::supported_game;
		return mode == game::practice_mode && scene == game::scene::round_play && pending == game::battle_phase::practice_fight;
	}
} // namespace pbd::practice
