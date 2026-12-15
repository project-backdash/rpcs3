#pragma once

// Replays: recording a match, the replay controls and viewer, takeover and rewind.

#include "Emu/PBD/emulator/rollback/pbd_rollback_session_common.h"
#include "Emu/PBD/core/replay/pbd_replay_checkpoint.h"
#include "Emu/PBD/core/replay/pbd_replay_set.h"

namespace pbd::session_runtime
{
	// Replay rewind: in-memory checkpoints once per second of fight and at each round start, restored through the
	// takeover restore. Never written to a file.
	struct rewind_point
	{
		takeover_anchor anchor{};
		std::shared_ptr<pbd::replay_checkpoint::image> sealed;
		bool journal_loaded = false;
		u32 round = 0;
		bool pinned = false;
		u64 bytes = 0;
	};
	// Diagnostic builds only: scripted control actions by boundary.
	struct replay_test_action
	{
		u32 boundary = 0;
		char kind = 0;
		s32 value = 0;
		u16 word = 0;
	};
	// Recording a match's inputs for its replay.
	struct match_replay_state
	{
		// Inputs-only replay publication is opt-in and bound to this load. A second match needs a new checkpoint load and run.
		bool requested = false, attempted = false, refused = false;
		pbd_live_replay live;
		bool context = false, battle_seen = false, stage_sync = false;
		const char* setup_error = nullptr;
		std::filesystem::path clean_state;
		std::string recipe_sha256, state_sha256;
		pbd::match_recording::lifecycle lifecycle;
		u32 segment = 0, next = 0;
		pbd::match_recording::observation end{};
		bool end_pending = false;
	};
	// Replays: session replays, the replay controls and the viewer.
	struct replay_state
	{
		bool vblank = false; // PBD_REPLAY_VBLANK=1: one virtual vblank per replayed tick (Emu/PBD/core/replay/pbd_replay_pacing.h).
		bool round_reconstructed = false;
		// PBD_SESSION_REPLAY follows recorded segment offsets; see docs/design/session-input-records.md.
		bool session_replay = false;
		std::map<u32, std::vector<std::array<u32, 3>>> inputs; // segment -> (offset, p1, p2) change points, increasing offsets
		std::map<u32, u32> sync;                               // segment -> frame counter the session synced at its start
		// The replay line's round (display only): counted from each rise of the fight flag within the match (last_fight_index: the
		// update before this boundary was a fight step), shown only while that round is being fought.
		u32 round = 0, round_start = 0;
		bool was_fighting = false;
		// Replay takeover: control pins the Retry/Return anchor and counts simulation frames, so pause and slow motion
		// never use them up.
		bool takeover = false, takeover_fast = false;
		// Replay controls: this PC's controller owns playback until it takes a fighter. Speed changes the vblank rate,
		// not the simulated frames.
		bool controls = false, paused = false, step = false, start_clean = false, taken = false;
		bool viewer_enabled = false;
		u32 viewer_bookmarked = 0; // 0 idle, 1 saving, 2 saved, 3 failed
		u32 bookmark_request = 0;
		u64 bookmark_requested_at = 0;
		std::filesystem::path bookmark_reply;
		pbd::replay_viewer::controller viewer{};
		std::vector<pbd::replay_viewer::round_row> viewer_rounds;
		std::array<pbd::replay_viewer::command_history, 2> viewer_history{};
		bool leave_held = false;
		s32 speed = 0;
		u32 control_port = 0; // 0 = the recording plays both sides, 1 = P1, 2 = P2 from this PC's controller
		u32 input_port = 0;   // Public Watch keeps its live controller on port 2, independently of the taken fighter.
		u16 pad = 0, pad_prev = 0;
		bool hud = false; // the HUD button (D-pad Up alone) at this boundary's read
		// The set score going into this replay's game, as the launcher kept it beside the file (pbd_replay_set.h).
		std::optional<pbd::replay_set::score> set;
		u32 end_index = 0; // an untouched replay ends after this many boundaries (0 = at the recording's end)
		u32 steps = 0;
		session_clock::time_point last_release{}, leave_from{};
		pbd::diagnostic_output control_file;
		fs::file viewer_event_file;
		// The authoritative input per tick from its first dispatch, so a correction keeps the replayed input; p1 | p2
		// << 16.
		std::vector<u32> values;
		// Fast forward to a match or a moment.
		struct fast_state
		{
			// Diagnostic builds: fast forward until match n-1 ends with the sound off; the game computes the same
			// frames at any vblank rate.
			u32 until_match = 0, rate = 240;
			// Fast forward to a moment, counted from the match's first battle-scene boundary.
			u32 to_match = 0, to_frame = 0;
			bool active = false;
			s64 saved_vblank = 60;
		} fast;
		// Trying a moment again: pause at the frame and hand that side to this PC's controller.
		struct take_state
		{
			u32 match = 0, frame = 0, port = 0;
			bool done = false;
			u32 resume_ms = 0; // PBD_REPLAY_TAKE_RESUME_MS: resume by itself after that long
		} take;
		// Control actions scripted by boundary (replay_test_action).
		struct test_state
		{
			std::optional<u16> pad_word;
			std::vector<replay_test_action> actions;
			usz next = 0;
			u32 steps = 0;
			bool step_resume = false, word_set = false;
			u32 choice_pending = 0; // prompt answer scripted before the prompt shows (1 = again, 2 = return)
			u16 word = 0;
			session_clock::time_point resume_at{};
		} test;
	};
	// Replay takeover: Take Control, its anchor, prompts and restores.
	struct takeover_state
	{
		std::atomic<u32> rewind_request{0}, rewind_ack{0};
		u32 rewind_to = 0, rewind_from = 0, rewind_pass = 0, rewind_pages = 0;
		u64 rewind_ns = 0;
		std::array<char, 16> rewind_action{};
		bool audit = false;
		pbd::replay_takeover::phase phase = pbd::replay_takeover::phase::watching;
		u32 port = 0, start = 0, start_frame = 0, match = 0, deadline = 0;
		u32 frames = 600, choice = 0; // prompt choice: 0 = Try again/Yes, 1 = Return to replay/No
		bool confirm_was_paused = false;
		bool timed_take = false;                // PBD_REPLAY_TAKE_SECONDS: the TAKE_AT moment starts a timed takeover (Try again)
		std::vector<std::array<u32, 3>> rounds; // (match, round, match frame of its first fight frame) seen in this run
		u32 next_round = 0;                     // R1: the fast forward runs until this round is being fought (0 = none)
		u32 next_match = 0;                     // Never carry an unavailable next round into another match.
		takeover_host_slot dispatch_slot{};
		takeover_host_slot capture_host{};
		takeover_anchor keyframe{};
		bool capture_pending = false;
		u32 capture_index = 0;
		bool fault_armed = false, redispatch = false, null_input = false, ignore_pad_until_release = false;
		u32 restore_pass = 0;
		std::string refusal;
		// Take Control asked for outside a fight (L3 / R3 during an intro): it starts at the round's first fight boundary.
		bool auto_start = false;
		std::vector<u32> audit_restored;
		// The one-boundary rollback bridge a long rewind re-enters its anchor through.
		struct bridge_state
		{
			// A successful long rewind re-enters its anchor as one ordinary rollback replay tick. That tick is simulation-only
			// and presentation-withheld; live rendering and the chosen input source begin at the following boundary.
			bool active = false;
			u32 from = 0;
			u32 side = 0;
			bool saved_correct = false;
			bool taken = false; // the restored anchor's replay.taken, applied when the bridge hands back to the recording
		} bridge;

		// The control clock has not started while armed, but the player can see the coming duration.
		u32 active_frames_left(u32 index) const noexcept
		{
			return phase == pbd::replay_takeover::phase::controlling && deadline > index ? deadline - index : 0;
		}

		u32 visible_frames_left(u32 index) const noexcept
		{
			return phase == pbd::replay_takeover::phase::armed ? frames : active_frames_left(index);
		}
	};
	// Replay rewind: in-memory checkpoints, seeks and their costs.
	struct rewind_state
	{
		bool enabled = false;
		u64 budget = 0, bytes = 0;
		std::vector<std::unique_ptr<rewind_point>> points;
		std::unique_ptr<pbd::replay_checkpoint::compressor> compressor;
		bool capture_pending = false, capture_pinned = false;
		u32 capture_index = 0, capture_round = 0;
		takeover_host_slot capture_host{};
		// The host slot as it stood at the start of this boundary's replay controls, before the round tracking: a restore
		// re-enters the boundary after it, which then sees a round start again exactly as the first time.
		takeover_host_slot dispatch_host{};
		// A seek in progress: the fast forward runs to this frame of this match, then the replay pauses there if it was paused.
		bool seeking = false, pause_after = false;
		u32 seek_match = 0, seek_frame = 0;
		// The in-game Settings menu (Esc) paused the replay; closing it resumes.
		bool settings_paused = false;
		u32 captures = 0, evictions = 0;
	};
	struct replay_playback
	{
		match_replay_state match_replay;
		replay_state replay;
		takeover_state takeover;
		rewind_state rewind;
	};
} // namespace pbd::session_runtime
