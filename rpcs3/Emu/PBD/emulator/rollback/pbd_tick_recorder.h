#pragma once

// What a session keeps of each tick: the battle's counters, the state hashes the two PCs compare and the checkpoint a
// correction goes back to.

#include "Emu/PBD/emulator/rollback/pbd_tick_call.h"

namespace pbd::session_runtime
{
	struct tick_recorder : tick_call
	{
		tick_sample& tick;

		// The counters and hashes (pbd_tick_state.cpp), in the order they run. A relaxed scope leaves out what a rollback
		// cannot keep identical outside a fight. read_counters() and verify_phase() return true when a guard ended the run.
		bool read_counters(bool soft_mode);
		void hash_combat(bool relaxed_scope);
		void hash_generator(bool relaxed_scope);
		void read_clocks();
		void keep_transition(); // what else a mismatch bundle holds of this boundary
		bool verify_phase(bool soft_mode);

		// The checkpoint (pbd_tick_checkpoint.cpp), and the write protection that records what the tick changes from it.
		void capture_checkpoint();
		void fill_checkpoint(ring_entry& entry);
		void name_unreadable_pages();
		void arm_checkpoint(ring_entry& entry);
	};
} // namespace pbd::session_runtime
