#pragma once

#include "Emu/PBD/core/practice/pbd_practice_display_model.h"

#include <span>

namespace pbd::practice
{
	// What clicking a control-bar group does: the same as pressing its button. Groups the pointer cannot act on stay none.
	enum class prompt_action : std::uint8_t
	{
		none,
		confirm,
		back,
		resume,
		frequency
	};
	// A pointer target's value is the action, plus this flag on the second key of a pair ("{l1}/{r1}": R1 raises the frequency).
	inline constexpr std::uint32_t prompt_second_key = 0x100;

	// One control-bar group: keys as glyph tokens ("{select}+{cross}", "{l1}/{r1}", "{dpad:ud}") and the action's label.
	struct prompt
	{
		std::string keys;
		std::string label;
		prompt_action action = prompt_action::none;
	};

	struct prompt_bar
	{
		std::array<prompt, max_prompts> items{};
		std::uint32_t count = 0;
		void add(std::string keys, std::string label, prompt_action action = prompt_action::none);
		std::span<const prompt> shown() const noexcept
		{
			return std::span(items).first(count);
		}
		bool offers(prompt_action action) const noexcept;
	};

	// What the dummy's recorder is doing; the logs have these numbers.
	enum class dummy_state : std::uint32_t
	{
		idle = 0,
		recording = 1,
		confirm = 2, // "Record this movement?": keep the take, record again or exit
		playing = 3, // a slot or a movement plays on the dummy
		ready = 5    // the player controls the dummy; nothing is recorded until SELECT+Circle
	};
	enum class menu_layout : std::uint8_t
	{
		list,
		decision
	};

	// A value row's choices; the longest list, Wake-up's fifteen, fills the list area.
	inline constexpr std::size_t max_options = 15;
	static_assert(after_contact_options <= max_options && pbd::practice::movement::technique_count <= max_options, "Offense's lists fit the option list");
	// A recorded Dummy Action's frequency weight: 0 keeps it recorded but never chosen.
	inline constexpr std::uint32_t min_frequency = 0, max_frequency = 10;

	// Whether actions are recorded but every one is at Frequency 0, so playback can never choose one.
	bool every_action_at_zero(const std::array<bool, slot_count>& playable, const std::array<std::uint32_t, slot_count>& frequencies) noexcept;

	// Defense rows: eight action slots, playback settings and Input Delay Frames; the end row applies to the chosen
	// movement only.
	namespace dummy_rows
	{
		using pbd::practice::slot_count;
		inline constexpr std::uint32_t interval = slot_count, movement = interval + 1, wavedash_speed = movement + 1,
									   movement_end = wavedash_speed + 1, trim = movement_end + 1, save_recordings = trim + 1,
									   load_recordings = save_recordings + 1, input_delay = load_recordings + 1, restore = input_delay + 1,
									   count = restore + 1;
	} // namespace dummy_rows
	// Which end the end row sets for a movement.
	enum class end_row : std::uint8_t
	{
		none,
		wavedash,
		dash
	};
	inline constexpr end_row end_row_for(pbd::practice::movement::preset kind) noexcept
	{
		using pbd::practice::movement::preset;
		return kind == preset::wavedash ? end_row::wavedash : kind == preset::forward_dash || kind == preset::backdash_cancel ? end_row::dash :
		                                                                                                                        end_row::none;
	}

	// The Wavedash Speed row's options, slowest first: 2 to 8 crouch dashes a second.
	inline constexpr std::uint32_t wavedash_speed_option(std::uint32_t speed) noexcept
	{
		return pbd::practice::movement::clamp_wavedash_speed(speed) - pbd::practice::movement::min_wavedash_speed;
	}
	inline constexpr std::uint32_t wavedash_speed_from_option(std::uint32_t option) noexcept
	{
		return pbd::practice::movement::min_wavedash_speed + option;
	}
	std::string wavedash_speed_text(std::uint32_t speed);
	// The option's help: how often a crouch dash starts, from the sequence's own passes.
	std::string wavedash_speed_help(std::uint32_t speed);

	// Practice Settings' row count in each training mode.
	inline constexpr std::uint32_t practice_row_count(training_mode mode) noexcept
	{
		return mode == training_mode::defense ? practice_rows::first + dummy_rows::count :
		                                        practice_rows::count;
	}
	struct page_window
	{
		std::uint32_t first = 0, count = 0, selected = 0;
	};
	// `first` is the row the page starts on now. It moves only as far as the selected row needs, so choosing a visible row
	// with the pointer never moves the rows under it.
	inline constexpr page_window visible_menu_rows(std::uint32_t rows, std::uint32_t selected, std::uint32_t capacity, std::uint32_t first = 0) noexcept
	{
		if (!rows || !capacity)
			return {};
		selected = std::min(selected, rows - 1);
		first = std::min({first, selected, rows > capacity ? rows - capacity : 0});
		if (selected - first >= capacity)
			first = selected - capacity + 1;
		return {first, std::min(rows - first, capacity), selected - first};
	}

	// The Defense row (a dummy_rows value) shown at a Practice Settings row, if that row belongs to the Defense setup.
	inline constexpr std::optional<std::uint32_t> defense_row(training_mode mode, std::uint32_t row) noexcept
	{
		if (mode != training_mode::defense || row < practice_rows::first || row - practice_rows::first >= dummy_rows::count)
			return std::nullopt;
		return row - practice_rows::first;
	}

	// Whether a Practice Settings row is Input Delay Frames, which both training modes list and share.
	inline constexpr bool input_delay_row(training_mode mode, std::uint32_t row) noexcept
	{
		return mode == training_mode::offense ? row == practice_rows::input_delay :
		                                        mode == training_mode::defense && row == practice_rows::first + dummy_rows::input_delay;
	}

	// The game option (0..4) shown at a Practice Settings row, if that row is one of Offense's game options.
	inline constexpr std::optional<std::uint32_t> game_option_row(training_mode mode, std::uint32_t row) noexcept
	{
		if (mode != training_mode::offense || row < practice_rows::first || row - practice_rows::first >= practice_rows::game_options)
			return std::nullopt;
		return row - practice_rows::first;
	}

	// What SELECT+Circle does in the fight: record, stop, start or stop playback, or toggle Offense's movement.
	enum class circle_chord : std::uint8_t
	{
		none,
		start_recording,
		stop_recording,
		start_playback,
		stop_playback,
		toggle_movement,
		needs_defense
	};
	inline constexpr circle_chord select_circle(training_mode mode, dummy_state state, bool offense_movement = false) noexcept
	{
		const bool toggles = mode == training_mode::offense && offense_movement;
		switch (state)
		{
		case dummy_state::ready: return circle_chord::start_recording;
		case dummy_state::recording: return circle_chord::stop_recording;
		case dummy_state::playing: return toggles ? circle_chord::toggle_movement : circle_chord::stop_playback;
		case dummy_state::idle: return mode == training_mode::defense ? circle_chord::start_playback :
			                           toggles                        ? circle_chord::toggle_movement :
			                                                            circle_chord::needs_defense;
		case dummy_state::confirm: break; // the question has the pad
		}
		return circle_chord::none;
	}

	// Character and Stage Selection stop playback first; an unfinished recording refuses.
	enum class selection_gate : std::uint8_t
	{
		go,
		stop_then_go,
		refuse
	};
	inline constexpr selection_gate selection_gate_for(dummy_state state) noexcept
	{
		return state == dummy_state::idle    ? selection_gate::go :
		       state == dummy_state::playing ? selection_gate::stop_then_go :
		                                       selection_gate::refuse;
	}

	// Whether the selection says playback stops: only for Defense's recorded actions, which stay stopped.
	inline constexpr bool selection_names_stop(training_mode mode, selection_gate gate) noexcept
	{
		return gate == selection_gate::stop_then_go && mode != training_mode::offense;
	}

	// Character selection opens the native selector; stage selection retains the current fighters.
	std::string selection_help(bool characters, bool names_stop);

	struct menu_option
	{
		std::string text;
		std::string note;
		std::string help;
		bool is_default = false;
		// An unavailable option is listed, dimmed, and Confirm on it does nothing.
		bool enabled = true;
	};

	struct dropdown
	{
		bool open = false;
		std::uint32_t row = 0;     // visible row the list belongs to
		std::uint32_t current = 0; // option in effect
		std::uint32_t focus = 0;   // highlighted option
		std::uint32_t count = 0;
		std::array<menu_option, max_options> options{};
	};

	// The pause menu on the 1280x720 canvas: the top of its panel, the rows of its list, and the option stack at the value
	// column, which hangs over the panel's right edge. The Settings menu has its rows in the same places.
	inline constexpr float menu_panel_top = 112.f;
	inline constexpr float menu_list_left = 396.f, menu_list_width = 812.f, menu_row_height = 28.f, menu_label_x = 415.f, menu_value_centre = 1044.f;
	inline constexpr float menu_stack_left = 849.f, menu_stack_width = 409.f;

	// Top of the option stack on the 1280x720 canvas: the option in effect lines up with its row where the panel allows,
	// otherwise the stack is pushed inside the panel's list area (y 153..608).
	float dropdown_top(float row_top, std::uint32_t current, std::uint32_t count) noexcept;

	// One L1/R1 step of a dummy slot's frequency weight, clamped to 0..10.
	std::uint32_t step_frequency(std::uint32_t value, bool up) noexcept;

	// Moves a highlight through n entries with wrap-around (menus, dropdowns and dialogs all wrap).
	std::uint32_t wrap_step(std::uint32_t value, std::uint32_t count, bool down) noexcept;

	// Questions the pause menu asks before acting. Each is a Yes / No dialog stacked over the menu and opens with No
	// highlighted, so a second press of Cross cannot act by accident.
	enum class confirm_kind : std::uint8_t
	{
		none,
		restore_defaults,
		character_selection,
		stage_selection,
		exit_practice,
		load_recordings,
		save_recordings
	};
	inline constexpr std::uint32_t answer_yes = 0, answer_no = 1, answer_count = 2;
	inline constexpr std::array<const char*, answer_count> answers{"Yes", "No"};
	// The answers to "Record this movement?", in the order it lists them.
	inline constexpr std::uint32_t take_keep = 0, take_record_again = 1, take_discard = 2, take_answer_count = 3;

	struct confirm_text
	{
		std::string message;
		std::string detail;
	};

	// The confirmation message for a question asked from the category in view.
	confirm_text confirm_message(confirm_kind kind, std::uint32_t page, training_mode mode = training_mode::offense, bool playback_stops = false);

	// What the renderer draws for an open question: the message, an optional detail line and the Yes / No options.
	struct confirm_dialog
	{
		bool open = false;
		std::string message;
		std::string detail;
		std::uint32_t focus = answer_no;
	};

	// Restore Defaults writes the game's five options in one native commit, packed into one word.
	inline constexpr std::size_t game_option_count = 5;
	inline constexpr std::array<std::uint32_t, game_option_count> game_option_maximum{dummy_action::highest, 1, 1, 2, 1};
	template <std::size_t N>
	inline void prepare_game_options(std::array<std::uint32_t, N>& options) noexcept
	{
		static_assert(N >= game_option_count);
		// Zero is an uninitialized Attack Data value. Committing it hides the game's HUD.
		if (options[3] == 0)
			options[3] = 1;
	}

	std::uint32_t pack_game_options(const std::array<std::uint32_t, game_option_count>& values) noexcept;
	std::array<std::uint32_t, game_option_count> unpack_game_options(std::uint32_t packed) noexcept;

	// Two-column pause menu: the category rail and the focused category's list.
	enum class rail_action : std::uint8_t
	{
		none,
		moved,
		entered,
		resume
	};

	struct column_focus
	{
		bool rail = true;
		std::uint32_t page = 0;
		std::uint32_t row = 0;
	};

	rail_action rail_step(column_focus& focus, std::uint16_t pressed, std::uint32_t pages, bool enterable = true) noexcept;
	bool list_back(std::uint16_t pressed) noexcept;
} // namespace pbd::practice
