#pragma once

#include "Emu/PBD/core/rollback/pbd_undo_restore.h"

// Replays: recording a match, the replay controls and viewer, takeover and rewind.

#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/PBD/core/replay/pbd_replay_checkpoint.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/replay/pbd_replay_set.h"
#include "Emu/PBD/core/replay/pbd_replay_takeover.h"
#include "Emu/PBD/emulator/replay/pbd_replay_boot.h"
#include "Emu/PBD/core/replay/pbd_match_recording.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_presentation.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match.h"
#include "Emu/PBD/emulator/replay/pbd_live_replay.h"
#include "Utilities/File.h"
#include "Emu/PBD/core/display/pbd_live_stats.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"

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
	// Recording a match's inputs for its replay.
	struct match_replay_state
	{
		// Inputs-only replay publication is opt-in and bound to this load. A second match needs a new checkpoint load and run.
		bool requested = false, attempted = false, refused = false;
		pbd::live_replay live;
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
		replay_boot::select_hold start;
		bool vblank = false;         // PBD_REPLAY_VBLANK=1: one virtual vblank per replayed tick (Emu/PBD/core/replay/pbd_replay_pacing.h).
		bool session_replay = false; // Diagnostic builds only: a text file plays both players (PBD_SESSION_REPLAY).
		std::map<u32, u32> sync;     // segment -> frame counter the session synced at its start
		// The round being fought, or the one just fought: the recording's number, else counted from each rise of the fight flag
		// within the match (last_fight_index: the update before this boundary was a fight step).
		u32 round = 0;
		bool was_fighting = false;
		// Replay takeover: control pins the Retry/Return anchor and counts simulation frames, so pause and slow motion
		// never use them up.
		bool takeover = false, takeover_fast = false;
		// Replay controls: this PC's controller owns playback until it takes a fighter. Speed changes the vblank rate,
		// not the simulated frames.
		bool controls = false, paused = false, step = false, taken = false;
		pbd::replay_viewer::bookmark_state viewer_bookmarked{};
		u32 bookmark_request = 0;
		u64 bookmark_requested_at = 0, bookmark_next_look = 0;
		std::filesystem::path bookmark_reply;
		pbd::replay_viewer::controller viewer{};
		std::vector<pbd::replay_viewer::round_row> viewer_rounds;
		std::array<pbd::replay_viewer::command_history, 2> viewer_history{};
		pbd::live_stats::leave_hold leave;
		s32 speed = 0;
		u32 control_port = 0; // 0 = the recording plays both sides, 1 = P1, 2 = P2 from this PC's controller
		u32 input_port = 0;   // Public Watch keeps its live controller on port 2, independently of the taken fighter.
		u16 pad = 0, pad_prev = 0;
		bool hud = false; // the HUD button (D-pad Up alone) at this boundary's read
		// The set score going into this replay's game, as the launcher kept it beside the file (pbd_replay_set.h).
		std::optional<pbd::replay_set::score> set;
		u32 steps = 0;
		session_clock::time_point last_release{};
		pbd::diagnostic_output control_file;
		// Fast forward to a match or a moment.
		struct fast_state
		{
			u32 rate = 240; // in Hz; the game computes the same frames at any vblank rate
			// The moment it runs to, counted from the match's first battle-scene boundary; match 0 = none.
			u32 to_match = 0, to_frame = 0;
			u32 to_round = 0; // R1 runs to the first fight of this round instead of a frame, within the same match.
			bool active = false;
		} fast;
	};
	// Replay takeover: Take Control, its anchor, prompts and restores.
	struct takeover_state
	{
		pbd::undo_restore::writer_pause rewind_pause;
		std::atomic<u32> rewind_request{0}, rewind_ack{0};
		u32 rewind_to = 0, rewind_from = 0, rewind_pass = 0, rewind_pages = 0;
		u64 rewind_ns = 0;
		rewind_action_name rewind_action{};
		pbd::replay_takeover::phase phase = pbd::replay_takeover::phase::watching;
		u32 port = 0, start = 0, start_frame = 0, match = 0, deadline = 0;
		u32 frames = 600, choice = 0; // choice: the time-up prompt's focused row
		takeover_host_slot dispatch_slot{};
		takeover_host_slot capture_host{};
		takeover_anchor keyframe{};
		bool capture_pending = false;
		u32 capture_index = 0;
		bool fault_armed = false, redispatch = false, null_input = false, ignore_pad_until_release = false;
		u32 restore_pass = 0;
		pbd::replay_takeover::refusal refusal{};
		// Take Control asked for outside a fight (L3 / R3 during an intro): it starts at the round's first fight boundary.
		bool auto_start = false;
		u16 recorded_word = 0; // The recording still owns this tick until the return point exists.
		u16 first_word = 0; // Retry replays the taken fighter's opening input on its hidden tick.
		// The one-boundary rollback bridge a long rewind re-enters its anchor through.
		struct bridge_state
		{
			// A successful long rewind re-enters its anchor as one ordinary rollback replay tick. That tick is simulation-only
			// and presentation-withheld; live rendering and the chosen input source begin at the following boundary.
			bool active = false;
			u32 from = 0;
			pbd::replay_takeover::owner next = pbd::replay_takeover::owner::recording; // who goes on after the bridge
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
		u64 budget = pbd::replay_rewind::memory_budget, bytes = 0;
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
		void seek(u32 match, u32 frame, bool pause) noexcept
		{
			seeking = true;
			seek_match = match;
			seek_frame = frame;
			pause_after = pause;
		}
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
