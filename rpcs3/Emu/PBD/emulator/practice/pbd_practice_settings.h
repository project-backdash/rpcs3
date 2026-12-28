#pragma once

// What Practice's settings change and keep: the dummy's rows and slots, the move list that fills them, Practice's memory, and the
// settings pages.

#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "Emu/PBD/emulator/practice/pbd_practice_panel.h"

#include <functional>

namespace pbd::session_runtime
{
	// A value row's dropdown: its options and the one in effect. Action rows (Resume, Restart, Remember, Exit, a slot
	// while a take is being recorded) have none, so Confirm acts on them directly.
	using choice_list = pbd::practice::menu::choice_list;

	// The dummy's rows and recorded slots, as the menu changes them and as the store keeps them.
	struct dummy_settings
	{
		practice_store::offense_rows& offense;
		practice_store::defense_rows& defense;
		u32& interval;
		bool& offense_off;
		u32& input_delay_frames;
		practice_state::reactions_state& reactions;
		practice_state::contact_state& contact;
		pbd::practice::dummy_move::session_bank& move_bank;
		practice_dummy& dummy;
		dummy_word_choice& chosen;
		u32& slot_moves_epoch;
		practice_view& view;
		dummy_options options;
		const u32 index;

		pbd::practice_store::dummy_rows memory_rows();
		pbd::practice_store::recordings memory_slots(u32 character);
		void memory_apply(const pbd::practice_store::dummy_rows& rows, const pbd::practice_store::recordings& slots);
		void restore_offense_defaults();
		void restore_defense_defaults();
		void offense_changed();
		bool clear_action_slot(u32 at);
		void log_playback_settings(u32 slot);
	};

	// The game's move list over the menu, which chooses the moves of a Defense slot or of Offense's Action After a Hit or Block.
	struct move_list_menu
	{
		pbd::practice::move_list_view::state& list;
		dummy_settings settings;
		game_call_queue calls;

		void open(u32 target);
		void input(u16 pressed, bool select);

	private:
		void close();
		void react_with(const std::vector<u32>& chosen);
	};

	// Practice's memory (pause_menu.memory) at a fight and its saves, and the named sets of the dummy's recordings. A save is of
	// the whole profile, so it reads every setting that is kept.
	struct memory_steps
	{
		dummy_settings settings;
		practice_pause_menu pause_menu;
		const practice_restart_state& restart;
		const bool& in_match;
		const u32& matches;

		void at_boundary();
		void save();
		// Saved game options hold the pause.
		bool holds_pause() const;

		choice_list set_choices(bool loading);
		void choose_set(bool loading, u32 position);
		bool set_name_input(u16 pressed);
		void save_set();
		void load_set();

	private:
		void new_fight();
		void new_dummy(u32 character);
		void restore_options();
		void end_restore(const char* reason);
		void poll_sets();
	};

	// A row of the settings pages that offers choices, bound to its page: the menu, the pad and the pointer all go through it.
	struct settings_line
	{
		const char* label;
		const char* help;
		// The options and the one in effect, with the default marked; none while the row's value cannot be read.
		std::function<choice_list()> choices;
		std::function<void(u32 option)> choose;
		// For a row that is dimmed at times: the help that says what it waits for, empty while it can be used.
		std::function<std::string()> waits;
	};

	// The same row in its page's table, in the .cpp file of the page. A new row is a line there, a member of the practice_store
	// struct that keeps it, whose initializer is what Restore Defaults brings back, and its name in pbd_practice_store_codec.h.
	template <class Page>
	struct page_line
	{
		u32 row;
		const char* label;
		const char* help;
		choice_list (Page::*choices)();
		void (Page::*choose)(u32 option);
		std::string (Page::*waits)() = nullptr;

		settings_line bind(const Page& page) const
		{
			settings_line out{label, help, std::bind_front(choices, page), std::bind_front(choose, page), {}};
			if (waits)
				out.waits = std::bind_front(waits, page);
			return out;
		}
	};

	template <class Page, std::size_t Rows>
	std::optional<settings_line> find_line(const Page& page, const page_line<Page> (&lines)[Rows])
	{
		for (const auto& line : lines)
			if (line.row == page.row)
				return line.bind(page);
		return std::nullopt;
	}

	// Each page holds what its rows read and change, and the row in question. find() gives nothing for a row that acts at once:
	// Restart, Remember this moment and Restore Defaults.

	// The rows of both training modes: Training Mode and Input Delay Frames.
	struct shared_page
	{
		dummy_settings settings;
		pbd::practice::training_mode& training_mode;
		pbd::practice::input_delay& input_delay;
		practice_menu_state& menu;
		const bool& pause_valid;
		const u32 row;

		std::optional<settings_line> find() const;

	private:
		choice_list training_mode_choices();
		void choose_training_mode(u32 option);
		std::string training_mode_waits();
		choice_list input_delay_choices();
		void choose_input_delay(u32 option);
	};

	struct offense_page
	{
		dummy_settings settings;
		game_call_queue calls;
		practice_menu_state& menu;
		const practice_route_snapshot& route; // the dummy's own action while Practice drives it
		const u32 row;

		std::optional<settings_line> find() const;

	private:
		choice_list game_option_choices();
		void choose_game_option(u32 option);
		std::string game_option_waits();
		choice_list wakeup_choices();
		void choose_wakeup(u32 option);
		choice_list throw_escape_choices();
		void choose_throw_escape(u32 option);
		choice_list technique_choices();
		void choose_technique(u32 option);
		std::string technique_waits();
		choice_list technique_speed_choices();
		void choose_technique_speed(u32 option);
		std::string technique_speed_waits();
		choice_list reaction_choices();
		choice_list recorded_reaction_choices();
		void choose_reaction(u32 option);
		choice_list counted_choices();
		void choose_counted(u32 option);
		choice_list times_choices();
		void choose_times(u32 option);
		std::string count_waits();
	};

	struct defense_page
	{
		dummy_settings settings;
		practice_pause_menu pause_menu;
		memory_steps store;
		const u32 row;

		std::optional<settings_line> find() const;

	private:
		choice_list action_slot_choices();
		void choose_action_slot(u32 option);
		choice_list interval_choices();
		void choose_interval(u32 option);
		choice_list movement_choices();
		void choose_movement(u32 option);
		choice_list movement_speed_choices();
		void choose_movement_speed(u32 option);
		std::string movement_speed_waits();
		choice_list dash_end_choices();
		void choose_dash_end(u32 option);
		choice_list wavedash_end_choices();
		void choose_wavedash_end(u32 option);
		std::string wavedash_end_waits();
		choice_list trim_choices();
		void choose_trim(u32 option);
		choice_list save_set_choices();
		void choose_save_set(u32 option);
		choice_list load_set_choices();
		void choose_load_set(u32 option);
	};

	struct restart_page
	{
		practice_restart_state& restart;
		practice_dummy& dummy; // writes Practice's log
		const u32& matches;
		const u32& match_start;
		const u32 index;
		const u32 row;

		std::optional<settings_line> find() const;
		void restore_defaults();

	private:
		choice_list position_choices();
		void choose_position(u32 option);
		choice_list direction_choices();
		void choose_direction(u32 option);
		choice_list switch_choices();
		void choose_switch(u32 option);
		void log_variant();
	};

	struct display_page
	{
		practice_view& view;
		practice_dummy& dummy; // writes Practice's log
		const u32 row;

		std::optional<settings_line> find() const;
		void restore_defaults();

	private:
		choice_list choices();
		void choose(u32 option);
		std::string waits();
		void log();
	};

	inline constexpr const char* dummy_busy = "Stop the dummy's recording or playback first.";
	// Wavedash Speed: crouch dashes a second, slowest first.
	choice_list wavedash_speed_choices(u32 current);
	std::string move_count_text(std::size_t count);
} // namespace pbd::session_runtime
