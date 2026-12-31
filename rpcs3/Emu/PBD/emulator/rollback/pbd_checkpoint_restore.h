#pragma once

// A checkpoint restore: the undo journal, the static pages, the readback and the owner's registers, written while no guest
// thread is claiming a voice.

#include "Emu/PBD/core/rollback/pbd_apply_checkpoint.h"
#include "util/types.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

class ppu_thread;

namespace pbd::session_runtime
{
	class checkpoint_memory_writer;
	struct ring_entry;

	using checkpoint_restore_options = pbd::checkpoint::options;
	struct checkpoint_restore_result : pbd::checkpoint::result
	{
		bool readback_ok = true;
		u64 written = 0, rewind_ns = 0, readback_ns = 0, readback_diff = 0, readback_excluded = 0;
		u64 suspend_ns = 0;
		const char* suspend_skipped = nullptr;
		std::string readback_spans;

		bool matches() const noexcept
		{
			return readback_ok && readback_diff == 0;
		}
	};

	struct checkpoint_restore_target
	{
		checkpoint_memory_writer& memory;
		const std::vector<u32>& pages;
		std::atomic<u32>& restores_started;
		bool list_differences;
		// Optional diagnostic suspension. False leaves the rewind to the caller.
		bool (*suspend)(ppu_thread&, const std::function<void()>&, checkpoint_restore_result&) = nullptr;
	};

	u32 write_memdump(const std::filesystem::path& stem, const std::vector<std::pair<u64, u64>>* only = nullptr);
	// `apply_undo` is the caller's own walk through its journal, run before the static pages are written; false when a write
	// failed.
	bool restore_checkpoint_memory(checkpoint_restore_target target, ppu_thread& ppu, ring_entry& entry, u32 from,
		const std::function<bool()>& apply_undo, checkpoint_restore_options options, checkpoint_restore_result& result);
} // namespace pbd::session_runtime
