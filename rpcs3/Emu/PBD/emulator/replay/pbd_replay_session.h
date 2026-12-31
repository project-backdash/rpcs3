#pragma once

// The replay's part of one boundary: its controls, the moments kept in memory and the restores that go back to them.
// Practice restarts from such a moment too. Nothing here knows the online match: a restore that has to end the run leaves
// its reason in the engine, and the boundary ends it.

#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/session/pbd_host_pace.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

#include <span>

namespace pbd::session_runtime
{
	// A replay's fast forward: the recorded inputs run at the fast rate with the sound off.
	inline void start_replay_fast(pbd::replay_pacing::channel& pacing, replay_playback& playback) noexcept
	{
		pbd::host_pace::run_at(pacing, playback.replay.fast.rate);
		pbd::player_volume::mute();
		playback.replay.fast.active = true;
	}

	// Forgets the fast forward and its targets. A restore calls it alone: it lands on its checkpoint at normal speed already
	// (restore_anchor resets the vblank rate and the sound), and an earlier target must not carry on from there.
	inline void drop_replay_fast(replay_playback& playback) noexcept
	{
		playback.replay.fast = {.rate = playback.replay.fast.rate};
	}

	// The end of a replay's fast forward: the vblank rate and the sound return to what they were.
	inline void end_replay_fast(pbd::replay_pacing::channel& pacing, replay_playback& playback, u32 index, u32 matches) noexcept
	{
		if (!playback.replay.fast.active)
			return;
		drop_replay_fast(playback);
		if (playback.replay.controls)
			playback.replay.viewer.barrier(playback.replay.pad_prev);
		pbd::host_pace::put_back(pacing);
		pbd::player_volume::restore();
		pbd_session_log.warning("Replay: fast forward ends at boundary %u (match %u played); normal speed and sound.", index, matches);
	}

	// One boundary's view of the replay (boundary::replays). Its references expire with the boundary call.
	struct replay_session
	{
		rollback_engine& engine;
		replay_playback& playback;
		practice_state& practice;
		ppu_thread& ppu;

		// The controls and what they show, before the boundary's inputs are chosen (pbd_replay_session_controls.cpp).
		replay_control_result apply_controls(u32 index);
		// Whether Start + Select have been held for as long as leaving takes.
		bool leave_held(std::span<const u16> pads, session_clock::time_point now = session_clock::now());
		replay_control_result replay_controls_at(u32 index);
		bool update_replay_round(u32 index, bool fighting);
		void finish_fast_playback(u32 index);
		void apply_speed();

		// The moment Take Control and Practice go back to, and the restore (pbd_replay_session_takeover.cpp).
		void forget_takeover() noexcept
		{
			playback.takeover.keyframe = {};
			playback.takeover.capture_pending = false;
			engine.rows.practice_anchor = {};
		}
		void save_takeover_host();
		void load_takeover_host(const takeover_host_slot& slot);
		bool capture_anchor(takeover_anchor& a, u32 index, const takeover_host_slot& host);
		bool capture_takeover(u32 index);
		void request_takeover_capture(u32 index);
		bool restore_takeover(pbd::replay_takeover::action action, pbd::replay_takeover::owner next, u32 from);
		bool restore_anchor(takeover_anchor& a, std::span<takeover_anchor* const> journals, pbd::replay_takeover::action action,
			pbd::replay_takeover::owner next, u32 from);
		void capture_checkpoints(u32 index, tick_sample& tick, update_sample& row);
		void finish_takeover_capture(u32 index, tick_sample& tick, update_sample& row);
		void complete_takeover_bridge(const update_sample& row);

		// The checkpoints a rewind goes back to (pbd_replay_session_rewind.cpp).
		void rewind_schedule(u32 index, bool fighting, bool round_start);
		void rewind_capture(u32 index);
		void compress_rewind_points();
		u64 trim_rewind_points(u64 total);
		void rewind_clear();
		void rewind_forget_after(u32 index);
		bool rewind_restore(u32 match_number, u32 frame, u32 round, u32 from, bool exact = false);
	};

	// The steps of replay_controls_at().
	struct replay_steps : replay_session
	{
		const u32 index;
		const bool fighting_now;
		replay_steps(replay_session call, u32 tick, bool previous_was_fighting)
			: replay_session(call), index(tick), fighting_now(previous_was_fighting) {}

		void log_event(const char* kind, s32 value);
		void set_pause(bool paused);
		void set_speed(s32 speed);
		bool take(u32 port, bool await_anchor = false);
		void publish();
		void start_takeover(u32 port);
		void arm_takeover(u32 port);
		void show_prompt(u16 held = pbd_local_pad_word());
		void end_take(pbd::replay_takeover::action action, u32 side);
		void try_again();
		void return_to_replay();
		void viewer_action(u16 pad);
		void prepare_control_boundary();
		replay_control_result wait_control_release();
		void bookmark_situation(u64 now_ms);
		void read_bookmark_reply(u64 now_ms);
		// What the replay's controls read: both controllers and the focused keyboard as one word, and each controller alone.
		struct control_input
		{
			std::array<u16, 2> pads{};
			u16 keys = 0; // the keyboard, or a test's script
			u16 word = 0;
			bool hud = false; // the HUD button is held
		};
		control_input read_controls() const;
		control_input read_controls(std::array<u16, 2> pads) const;
		void read_pad();
		void act_on_pad(const std::array<u16, 2>& pads, u16 pad, u16 keys = 0);

		// Rewind, fast forward, round jumps and instant Take Control.
		void begin_fast_to(u32 match_number, u32 frame, u32 round = 0);
		void seek_after_restore(u32 frame, bool paused_after);
		void seek_to(u32 frame, bool exact = false);
		void seek_by(s32 delta);
		void go_to_round(u32 round);
		void take_over(u32 side);
		bool fast_controls();
		void settings_pause();
	};
} // namespace pbd::session_runtime
