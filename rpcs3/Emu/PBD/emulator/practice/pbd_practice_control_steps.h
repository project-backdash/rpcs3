#pragma once

// Practice's steps at one boundary.

#include "Emu/PBD/emulator/practice/pbd_practice_settings.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::session_runtime
{
	// Reads what the frame that just ran did, for the input display, the fighters' panels and the pop-ups.
	struct frame_watch
	{
		practice_findings& found;
		const practice_completed_words& completed;
		const dummy_word_choice& chosen;
		practice_dummy& dummy;
		practice_view& view;
		ppu_thread& ppu;
		const u32 index;

		void input_history();
		void movement_streak();
		void input_precision();
		void discard_unplayed(const practice_pause_observation& pause, bool advancing);
		void damage(const practice_pause_observation& pause, bool advancing, bool counter_jump);
		void log_events();
		void frame_data(const practice_pause_observation& pause);
		void log_frame_data(u32 side, u32 counter);
		void punishment(const practice_pause_observation& pause);
	};

	// What this boundary asks of the menu, from the pad, from the in-game Settings menu and from the game itself.
	struct menu_requests
	{
		bool start = false;           // START opens the menu, or ends a take.
		bool settings_opened = false; // Esc opened Settings over the fight, which pauses it as START does.
		bool settings_left = false;   // Return to Game was chosen there.
		bool game_paused = false;     // The game paused by itself: Practice's menu takes the pause over.
	};

	// The end of a take and the question asked about it.
	struct take_actions
	{
		practice_pause_menu pause_menu;
		dummy_options options;
		practice_dummy& dummy;
		dummy_word_choice& chosen;
		pbd::practice::training_mode& training_mode;
		const bool& in_match;
		const std::filesystem::path& directory;
		const u32 index;

		bool stop_recording_action(const menu_requests& asked, bool stop_chord, std::size_t stop_chord_tail);
		void stop_unreadable_dummy(u16 pad, session_clock::time_point now);
		bool answer_take(u16 pressed);
		void answer_take_without_pause(u16 pressed);
		void show_recorded_slot();
	};

	// The mouse on the menu. What a click or the wheel does is added to the pressed buttons.
	struct menu_pointer
	{
		practice_menu_state& menu;
		const practice_view& view;
		practice_dummy& dummy;
		menu_cursor cursor;
		game_call_queue calls;
		std::optional<settings_line> focused; // the focused row's, whose dropdown can be open

		bool act(const pbd::practice::mouse::command& mouse, u16& pressed);

	private:
		bool page(const pbd::practice::mouse::command& mouse, bool list_menu);
		bool option(const pbd::practice::mouse::command& mouse, u16& pressed, bool list_menu);
		bool prompt(const pbd::practice::mouse::command& mouse, u16& pressed, bool list_menu);
		bool row(const pbd::practice::mouse::command& mouse, u16& pressed, bool list_menu);
	};

	// The steps of practice_controls_at() at one boundary.
	struct practice_control_steps : practice_steps
	{
		replay_session replays; // keeps the remembered moment and goes back to it
		u32& pending_end;       // Exit Practice ends the session (session_state)
		const u32 index;
		bool& restored;
		practice_control_steps(boundary& call, u32 tick, bool& did_restore)
			: practice_steps(call), replays(call.replays()), pending_end(call.engine.session.pending_end), index(tick), restored(did_restore) {}

		// The queue of calls into the game, and the menu that opens over the fight, at this boundary.
		game_call_queue calls()
		{
			return {practice.sounds, practice.native.request, practice.dummy, index};
		}
		practice_pause_menu pause_menu()
		{
			return {practice.menu, practice.view, practice.pause, practice.native, practice_memory, practice.training_mode,
				practice.boundary_counter, calls()};
		}
		menu_cursor cursor()
		{
			return {practice.menu, practice.training_mode, practice.dummy, practice_memory};
		}
		take_actions take()
		{
			return {pause_menu(), options(), practice.dummy, practice.chosen, practice.training_mode, run.in_match, run.directory, index};
		}
		dummy_settings settings()
		{
			return {.offense = practice.offense, .defense = practice.defense, .interval = practice.interval, .offense_off = practice.offense_off,
				.input_delay_frames = practice.input_delay_frames, .reactions = practice.reactions, .contact = practice.contact,
				.move_bank = practice.move_bank, .dummy = practice.dummy, .chosen = practice.chosen,
				.slot_moves_epoch = practice.menu.slot_moves_epoch, .view = practice.view, .options = options(), .index = index};
		}

		move_list_menu move_list()
		{
			return {practice.menu.move_list, settings(), calls()};
		}
		memory_steps store()
		{
			return {settings(), pause_menu(), practice.restart, run.in_match, run.matches};
		}
		menu_pointer pointer()
		{
			return {practice.menu, practice.view, practice.dummy, cursor(), calls(), row_line(practice.menu.row)};
		}
		restart_page restart_settings(u32 row)
		{
			return {practice.restart, practice.dummy, run.matches, run.match_start, index, row};
		}
		display_page display_settings(u32 row)
		{
			return {practice.view, practice.dummy, row};
		}
		std::optional<std::array<u32, pbd::practice::game_option_count>> game_values()
		{
			return read_game_options(practice.native, practice.reactions);
		}
		pbd::game_lifecycle::scope lifecycle_scope()
		{
			return fight_scope(run.matches, run.match_start);
		}

		bool can_change_situation();
		void log_select(u32 index);
		std::optional<replay_control_result> opening_request();
		void observe_frame();
		std::optional<replay_control_result> observe_stage_load();
		void update_dummy_moves();
		void follow_chosen_moves(bool moves_set);
		std::optional<replay_control_result> apply_reset();
		void complete_reset(const pbd::game_lifecycle::practice_reset& command, const pbd::game_lifecycle::receipt& receipt);
		void report_walls();
		void trace_pad(u16 host, u16 pad, u16 pressed);
		void log_health();
		void leave();
		void lesson_boundary();
		pbd::practice::lesson_game read_lesson_game();
		void remember_position();
		bool refresh_remembered_moment();
		void return_to_moment();
		void queue_reset(pbd::game_lifecycle::placement target, pbd::game_lifecycle::placement_variant variant);
		void restart_chord(u16 chord);
		std::optional<settings_line> row_line(u32 row);
		choice_list row_choices(u32 row);
		void choose_row(u32 row, u32 option);
		bool dummy_settled();
		void dummy_settle(const char* reason);
		void restore_defaults();
		std::optional<bool> restore_game_options();
		bool shown_row_enabled(u32 row);
		void queue_selection(bool characters);
		void answer_confirm(bool yes);
		void publish();
		void read_pad();
		void update_pause_requests();
		menu_requests read_requests(u16 pressed, bool select, bool start);
		bool wait_practice_reset(u16 pad, bool select, u16 chord_pressed);
		void open_requested_panel(u16 pad, const menu_requests& asked);
		bool release_practice_input(u16 pad, bool select, u16 chord_pressed);
		bool read_without_pause(u16 pressed);
		void navigate_without_pause(u16 pressed);
		void select_circle_chord(session_clock::time_point now);
		void read_pointer(u16& pressed);
		bool menu_navigation(u16 pressed, bool select, bool settings_left);
		void navigate_question(u16 pressed);
		void navigate_dropdown(u16 pressed);
		void choose_dropdown_option(u32 option);
		void navigate_categories(u16 pressed);
		void navigate_rows(u16 pressed);
		void activate_practice_row();
		void activate_restart_row(u32 row);
		void ask_selection(pbd::practice::confirm_kind question);
		void record_chord(u16 pressed, bool select, u16 chord_pressed, session_clock::time_point now);

		struct native_menu;
		void publish_menu_identity();
		u32 publish_dummy_state();
		const char* dummy_chord();
		void publish_control_hints(bool situation_ready, bool remembered_ready, bool r3_remembers);
		void publish_native_menu(bool decision, bool remembered_ready, bool situation_ready, u32 timer_frames);
		std::optional<replay_control_result> native_calls(bool& guest_called);
	};
} // namespace pbd::session_runtime
