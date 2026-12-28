#pragma once

// A checkpoint restore: the undo journal, the static pages, the readback and the owner's registers, written while no guest
// thread is claiming a voice.

#include "Emu/PBD/emulator/rollback/pbd_rollback_engine.h"

#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace pbd::session_runtime
{
	struct checkpoint_restore_options
	{
		bool readback;        // read the restored memory again and note what differs
		bool strict_readback; // and let a difference fail the restore
		bool count_present_restore;
	};
	struct checkpoint_restore_result
	{
		bool started = false; // A failed write may already have changed guest memory.
		bool undo_ok = false, write_ok = false, voice_refused = false, voice_history_refused = false;
		bool restore_counted = false, readback_ok = true;
		u64 written = 0, rewind_ns = 0, readback_ns = 0, readback_diff = 0, readback_excluded = 0;
		u64 suspend_ns = 0;
		const char* suspend_skipped = nullptr;
		std::string readback_spans;
	};

	u32 write_memdump(const std::filesystem::path& stem, const std::vector<std::pair<u64, u64>>* only = nullptr);
	// `apply_undo` is the caller's own walk through its journal, run before the static pages are written; false when a write
	// failed.
	bool restore_checkpoint_memory(rollback_engine& engine, ppu_thread& ppu, ring_entry& entry, u32 from,
		const std::function<bool()>& apply_undo, checkpoint_restore_options options, checkpoint_restore_result& result);
} // namespace pbd::session_runtime
