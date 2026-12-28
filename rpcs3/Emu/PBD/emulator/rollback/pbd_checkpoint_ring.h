#pragma once

#include "Emu/PBD/emulator/rollback/pbd_checkpoint_capture.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_memory.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"

#include <filesystem>
#include <vector>

namespace pbd::session_runtime
{
	// The static-page checkpoints, the tick trace and its probe.
	struct checkpoint_state
	{
		// Tick boundary records live in their own file.
		bool tick = false;
		pbd::diagnostic_output tick_file;
		checkpoint_pages pages; // None when the run keeps no checkpoints.
		std::filesystem::path capture_directory;
		checkpoint_memory_writer memory;
		u32 exclusion_file_ranges = 0;
		bool unreadable_named = false; // The log has named the pages a capture could not read.
		// Checkpoint ring: one entry per boundary, slot index % ring.size(). A restore to m writes each page back once, from
		// the earliest of the entries m..T-1 that kept a copy (undo_restore::plan).
		std::vector<ring_entry> ring;
	};
} // namespace pbd::session_runtime
