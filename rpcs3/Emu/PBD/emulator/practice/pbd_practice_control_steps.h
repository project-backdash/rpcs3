#pragma once

// Practice's steps at one boundary. Included by pbd_rollback_tick_dispatch.h, after the boundary.

#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"

// The steps of practice_controls_at() at one boundary.
namespace pbd::session_runtime
{
	struct practice_control_steps : practice_steps
	{
		u32& index;
		bool& restored;
		practice_control_steps(practice_steps steps, u32& tick, bool& did_restore)
			: practice_steps(steps), index(tick), restored(did_restore) {}

		// Restart Position choices in menu order; the placement enum also has the round-start value the menu never offers.
		static constexpr std::array<pbd::game_lifecycle::placement, 7> practice_restart_choices{
			pbd::game_lifecycle::placement::centre, pbd::game_lifecycle::placement::remembered,
			pbd::game_lifecycle::placement::left_wall, pbd::game_lifecycle::placement::right_wall,
			pbd::game_lifecycle::placement::foreground_wall, pbd::game_lifecycle::placement::background_wall,
			pbd::game_lifecycle::placement::random};
		// The game's five practice options (Dummy Action, Counter Hit, Game Input Display, Game Attack Data, Game Hit
		// Analysis) at their offsets in the game's practice object, with the largest value each accepts.
		static constexpr std::array<u32, pbd::practice::game_option_count> practice_option_offsets{0x6c, 0x30, 0x3c, 0x14, 0x18};
		static constexpr std::array<u32, pbd::practice::game_option_count> practice_option_maximum = pbd::practice::game_option_maximum;
		// A value row's dropdown: its options and the one in effect. Action rows (Resume, Restart, Remember, Exit, a slot
		// while a take is being recorded) have none, so Confirm acts on them directly.
		using practice_choice_list = pbd::practice::menu::choice_list;

		std::optional<replay_control_result> opening_request();
		void prepare_opening_selection(pbd::practice::start::state& entry, session_clock::time_point now, bool context, u32 mode, u32 scene, u32 pending);
		void advance_opening_selection(pbd::practice::start::state& entry, session_clock::time_point now, bool context, u32 mode, u32 scene, u32 pending);
		void write_opening_looks(const pbd::practice::start::state& entry);
		void observe_frame();
		void update_movement_streak();
		void update_input_precision();
		void discard_unplayed_input(const practice_pause_observation& pause, bool advancing);
		void update_input_history(bool advancing);
		void update_damage(const practice_pause_observation& pause, bool advancing, bool counter_jump);
		void publish_frame_data(const practice_pause_observation& pause);
		void judge_punishment(const practice_pause_observation& pause);
		std::optional<replay_control_result> observe_stage_load();
		void scripted_recording();
		void update_dummy_moves();
		std::optional<replay_control_result> apply_reset();
		void abandon_reset(const char* reason);
		void complete_reset(const pbd::game_lifecycle::practice_reset& command, const pbd::game_lifecycle::receipt& receipt);
		void log_reset_receipt(const pbd::game_lifecycle::practice_reset& command, const pbd::game_lifecycle::receipt& receipt);
		void practice_wall_report();
		std::string write_wall_polygons(const pbd::game_lifecycle::scope& lifetime, const pbd::game_lifecycle::wall_report& report, bool general, bool all);
		void trace_pad(u16 host, u16 pad, u16 pressed);
		void log_health();
		void close_panel();
		void resume_native();
		void leave();
		void queue_native(pbd::practice::native::operation kind, u32 value = 0,
			pbd::practice::native::option choice = pbd::practice::native::option::action);
		void queue_sound(pbd::practice::native::sound value);
		u32 pointer_context();
		auto lifecycle_scope();
		void lesson_boundary();
		pbd::practice::lesson_game read_lesson_game();
		void remember_position();
		bool refresh_remembered_moment();
		void queue_reset(pbd::game_lifecycle::placement target, pbd::game_lifecycle::placement_variant variant);
		void restart_chord(u16 chord);
		void open_panel();
		u32 practice_row_count();
		u32 practice_row_step(bool down);
		auto practice_slot_name(u32 slot);
		std::optional<u32> practice_defense_row(u32 row);
		std::optional<u32> practice_focused_slot();
		bool practice_frequency_row();
		std::optional<std::array<u32, pbd::practice::game_option_count>> practice_game_values();
		practice_choice_list practice_choices(u32 row);
		std::optional<u32> practice_sub_list_opener(u32 row);
		std::string practice_reaction_name();
		std::string practice_moves_label(const std::vector<u32>& ids);
		void practice_open_move_list(u32 target);
		void practice_close_move_list();
		void practice_move_list_input(u16 pressed, bool select);
		void log_display();
		void practice_set_training_mode(pbd::practice::training_mode mode);
		void practice_choose(u32 row, u32 option);
		bool choose_offense_reaction(u32 option);
		bool choose_training_setting(u32 row, u32 option);
		bool choose_offense_movement(u32 row, u32 option);
		bool choose_restart_setting(u32 row, u32 option);
		bool choose_display_setting(u32 row, u32 option);
		void choose_defense_setting(u32 row, u32 option);
		bool choose_defense_movement(u32 row, u32 option);
		bool clear_dummy_slot(u32 row);
		bool practice_dummy_settled();
		void practice_dummy_settle(const char* reason);
		pbd::practice::selection_gate practice_selection_gate();
		void restore_defaults();
		void restore_offense_defaults();
		bool shown_row_enabled(u32 row);
		void open_confirm(pbd::practice::confirm_kind kind);
		void queue_selection(bool characters);
		void answer_confirm(bool yes);
		void publish();
		void read_pad();
		void update_pause_requests();
		bool practice_leave_held(bool select, bool start, session_clock::time_point now);
		std::array<bool, 4> requested_practice_actions(u16 pressed, bool select, bool start);
		bool wait_practice_reset(u16 pad, bool select, u16 chord_pressed);
		bool stop_recording_action(bool start_press, bool stop_chord, bool takeover, std::size_t stop_chord_tail);
		void open_requested_panel(u16 pad, bool start_press, bool settings_pause, bool takeover);
		void stop_unreadable_dummy(u16 pad, session_clock::time_point now);
		bool release_practice_input(u16 pad, bool select, u16 chord_pressed);
		bool read_without_pause(u16 pressed);
		void select_circle_chord(session_clock::time_point now);
		void mouse_option(const pbd::practice::mouse::command& mouse, u16& pressed, bool list_menu, bool& accepted);
		void mouse_prompt(const pbd::practice::mouse::command& mouse, u16& pressed, bool list_menu, bool& accepted);
		void mouse_row(const pbd::practice::mouse::command& mouse, u16& pressed, bool list_menu, bool& accepted);
		bool navigate_dropdown(u16 pressed);
		bool navigate_categories(u16 pressed);
		void activate_practice_row();

		// read_pad()'s parts: the mouse on the menu, the take's question, the menu's controls and the dummy chords.
		void menu_pointer(u16 pad, u16& pressed, bool settings_claim);
		bool confirm_dialog(u16 pressed);
		bool menu_navigation(u16 pressed, bool select, bool settings_resume);
		void record_chord(u16 pressed, bool select, u16 chord_pressed, session_clock::time_point now);

		struct native_menu;
		void publish_menu_identity();
		u32 publish_dummy_state();
		void publish_categories();
		void publish_control_hints(bool situation_ready, bool remembered_ready, bool r3_remembers);
		void publish_native_menu(bool decision, bool remembered_ready, bool situation_ready, u32 timer_frames);
		std::optional<replay_control_result> native_calls(bool& guest_called);
		std::optional<replay_control_result> native_outcome(const pbd::practice::native::request& command,
			const pbd::practice::native::result& result, bool silent);

		// Practice's memory at a fight and its saves.
		void memory_boundary();
		void memory_fight();
		void memory_dummy(u32 character);
		void memory_restore();
		void memory_restore_done(const char* reason);
		void memory_save();
		practice_choice_list recording_set_choices(bool loading);
		void recording_set_choose(bool loading, u32 position);
		bool recording_set_name_input(u16 pressed);
		void recording_set_save();
		void recording_set_apply();
		void recording_set_poll();
		pbd::practice_store::dummy_rows memory_rows();
		pbd::practice_store::recordings memory_slots(u32 character);
		void memory_apply(const pbd::practice_store::dummy_rows& rows, const pbd::practice_store::recordings& slots);
	};
} // namespace pbd::session_runtime

// The playback steps of practice_dummy_word() that end a reaction or start the next cycle. index refers to
// practice_dummy_word()'s tick index.
namespace pbd::session_runtime
{
	struct dummy_word_steps : practice_steps
	{
		u32& index;
		dummy_word_steps(practice_steps steps, u32& tick) : practice_steps(steps), index(tick) {}

		void end_reaction(const char* reason);
		bool next_cycle();
	};
} // namespace pbd::session_runtime

inline auto pbd::session_runtime::practice_control_steps::lifecycle_scope()
{
	const u64 generation = (u64{engine.session.matches} << 32) | (u64{engine.session.match_start} + 1);
	return pbd::game_lifecycle::observe_scope(generation, generation);
}

inline auto pbd::session_runtime::practice_control_steps::practice_slot_name(u32 slot)
{
	return fmt::format("Dummy Action %u", slot + 1);
}
