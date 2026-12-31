#pragma once

// A correction: the restore of the window's first tick, its execution with the inputs now known, and the record of both.

#include "Emu/PBD/emulator/rollback/pbd_checkpoint_restore.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_call.h"

#include <span>

namespace pbd::session_runtime
{
	// Tells the renderer to withhold the next `count` frames, which the session is about to run again, when that is what
	// becomes of them.
	void mark_replayed_frames(correction_state& correction, pbd::replay_pacing::channel& pacing, u32 count);
	// Before the first of them runs. An online game leaves out a part of its drawing only when the frame is not shown.
	void prepare_replayed_frames(replayed_frames frames, pbd::replay_pacing::channel& pacing, bool online);

	// What the restore of one correction did and what it cost, for its row in the journal.
	struct restore_report
	{
		checkpoint_restore_result memory;
		bool checked = false; // The restored pages were read back and compared.
		u64 restore_ns = 0, rearm_ns = 0;
		// Where the renderer stood just before.
		u64 rsx_ended = 0, rsx_skipped = 0;
		u32 rsx_parked = 0, rsx_get = 0, rsx_put = 0;
	};

	// Journal-only observations. The builder cannot alter the window, its pacing or the peer.
	correction_journal::window_record completed_window(const correction_state& correction, const pbd::replay_pacing::channel& pacing,
		correction_counters counts, bool replay_vblank, u64 wall_ns);

	// The undo journals of the window. False when one of them is missing or a write failed.
	bool apply_undo(undo_walk& undo, checkpoint_memory_writer& memory, std::span<const ring_entry> ring, u32 first, u32 index);

	struct correction_steps : tick_call
	{
		const bool replay_vblank; // each replayed frame needs a credit for its vblank wait

		// A peer or a ledger corrects at the earliest mismatch it learns; a forced correction at its one boundary.
		bool learned() const
		{
			return match.peer.enabled || diagnostic_hooks::ledger_delay(engine);
		}

		// The first live boundary after a window ends it and records it (pbd_rollback_session_correction.cpp).
		void close_window();
		void start_record(session_clock::time_point restore_begin);
		const char* restore_refusal(const ring_entry& entry) const;
		// Goes back when this boundary is the one to correct at. True then: the boundary's own tick does not run now.
		bool restore_window(bool roll_trigger);

		// Before the restore (pbd_correction_memory.cpp): the renderer and the guest's locks, then the memory itself.
		void note_renderer(restore_report& report);
		void wait_locks();
		// False when the memory could not be restored; the run is then ended.
		bool restore_memory(ring_entry& entry, restore_report& report);
		// The correction's row. `refusal`: why it did not go back; null when it did.
		void write_summary(const restore_report& report, const char* refusal);

		// After it (pbd_correction_execution.cpp).
		void rearm_entry(ring_entry& entry, restore_report& report);
		void start_execution(const ring_entry& entry);
		// False when the frame's start time could not be written; the run is then ended.
		bool resume_clock(const ring_entry& entry);
	};
} // namespace pbd::session_runtime
