#pragma once

// The rest of one boundary once its tick index and row are known: handle() runs the boundary's stages; fail() ends the
// run at a guard and soft_fail() records a round-transition guard and goes on. index and row refer to run()'s locals.
namespace pbd::session_runtime
{
	struct tick_dispatch : boundary
	{
		const u32& index;
		update_sample& row;
		bool fight_frame = false;
		tick_dispatch(boundary call, const u32& tick, update_sample& sample) : boundary(call), index(tick), row(sample) {}

		tick_dispatch(boundary, const u32&&, update_sample&) = delete;

		void fail(const char* message);
		void soft_fail(const char* message);
		void handle(bool soft_mode);
		void commit_spectator();

		// handle()'s parts, in the order they run: the entry stage and its steps, then the input stages.
		void entry_stage(bool soft_mode);
		bool prepare_battle_clock();
		bool adapt_frame_clock();
		bool read_boundary_input(bool soft_mode, bool& round_reset);
		bool verify_boundary_scene(bool scene_read, const std::array<be_t<u32>, 2>& scene_now, bool soft_mode);
		bool advance_native_match();
		bool verify_direct_replay();
		bool verify_spectator_replay();
		void write_boundary_snapshots();
		void record_match_options_digest();
		void record_match_stage_digest();
		void record_match_transition(bool battle, const std::array<be_t<u32>, 2>& scene_now);
		void read_lobby_battle(pbd::match_recording::observation& observed, pbd::lobby_set::context& context, const std::array<be_t<u32>, 2>& scene_now);
		void read_match_replay_context();
		void session_scenes(bool scene_read, const std::array<be_t<u32>, 2>& scene_now);
		bool lobby_set_observation(bool scene_read, const std::array<be_t<u32>, 2>& scene_now);
		void match_replay_observation(bool scene_read, const std::array<be_t<u32>, 2>& scene_now);
		bool tick_record(bool round_reset, const std::array<be_t<u32>, 2>& scene_now, bool soft_mode);
		void begin_throw_break_tick();
		bool correction();
		void close_replayed_interval();
		bool peer_boundary(bool& roll_trigger);
		bool auto_input_delay();
		void assign_phase_delay(bool lockstep);
		void sync_timing(session_clock::time_point hold_from, bool lockstep, double& one_way_us, double& sync_error);
		void adjust_peer_timeline(bool error_valid, double error, bool lockstep);
		bool control_hold();
		bool read_tick_counters(tick_sample& tick, bool soft_mode);
		void hash_tick_combat(tick_sample& tick, bool relaxed_scope);
		void hash_tick_generator(tick_sample& tick, bool relaxed_scope);
		void hash_tick_effects(tick_sample& tick);
		bool verify_tick_phase(tick_sample& tick, bool round_cut, bool soft_mode);
		void capture_tick_checkpoint(tick_sample& tick);
		void arm_tick_checkpoint(tick_sample& tick, ring_entry& entry);
		void capture_replay_checkpoints(tick_sample& tick);
		void read_replay_score(pbd::match_recording::observation& observed);
		void input_stages(bool soft_mode);
		bool read_input_counter(bool soft_mode);
		bool inject_input(u32 port, port_sample& sample, u32 raw);
		bool verify_input(u32 port, port_sample& sample, u32 raw);
		void read_practice_input(u32 port, const port_sample& sample, u32& raw);

		// A correction: the restore of the window's first tick and its re-execution (pbd_rollback_session_correction.cpp,
		// pbd_correction_memory.cpp, pbd_correction_execution.cpp).
		bool restore_window(bool roll_trigger);
		bool apply_correction_undo();
		void write_correction_summary(const char* reason);
		void wait_correction_renderer();
		void wait_correction_locks();
		bool restore_correction_memory(ring_entry& entry);
		void rearm_correction_entry(ring_entry& entry);
		void start_corrected_execution(const ring_entry& entry);
		bool resume_correction_clock(const ring_entry& entry);
	};
} // namespace pbd::session_runtime

#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"

// The steps of replay_controls_at() at one boundary.
namespace pbd::session_runtime
{
	struct replay_steps : boundary
	{
		u32& index;
		const bool& fighting_now;
		replay_steps(boundary call, u32& tick, const bool& fighting) : boundary(call), index(tick), fighting_now(fighting) {}

		void log_event(const char* kind, s32 value);
		void apply_speed();
		void set_pause(bool paused);
		void set_speed(s32 speed);
		void take(u32 port);
		void publish();
		void start_takeover(u32 port);
		void arm_takeover(u32 port);
		void show_arm_prompt(u32 port, bool was_paused);
		void cancel_arm_prompt();
		void show_prompt(u16 held = pbd_local_pad_word());
		void jump(const char* action, u32 match_number, u32 frame, u32 side);
		void try_again();
		void return_to_replay();
		void previous_round();
		void next_round();
		void viewer_action(u16 pad);
		void prepare_control_boundary();
		void take_requested_moment();
		bool finish_takeover_action();
		replay_control_result wait_control_release();
		void bookmark_situation();
		void read_pad();
		static u64 now_ms() noexcept;

		// Rewind, fast forward, round jumps and instant Take Control.
		void begin_fast_to(u32 match_number, u32 frame);
		void seek_to(u32 frame, bool exact = false);
		void seek_by(s32 delta);
		void go_to_round(u32 round);
		void take_over(u32 side);
		bool seek_poll();
		void settings_pause();
	};
} // namespace pbd::session_runtime
