#pragma once

// A checkpoint restore: the undo journal, the static pages, the readback and the owner's registers, written under the
// voice lease and, when the correction asks for it, with every other guest CPU thread suspended.

namespace pbd::session_runtime
{
	struct checkpoint_restore_options
	{
		bool readback, strict_readback, count_present_restore;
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
	class checkpoint_voice_lease
	{
		ppu_thread& m_owner;
		bool m_acquired;

	public:
		explicit checkpoint_voice_lease(ppu_thread& owner) noexcept
			: m_owner(owner), m_acquired(pbd::fn_hook::voice_restore_begin(owner)) {}
		~checkpoint_voice_lease() noexcept
		{
			if (m_acquired)
				pbd::fn_hook::voice_restore_end();
		}
		checkpoint_voice_lease(const checkpoint_voice_lease&) = delete;
		checkpoint_voice_lease& operator=(const checkpoint_voice_lease&) = delete;
		bool owns(const ppu_thread& owner) const noexcept
		{
			return m_acquired && &m_owner == &owner;
		}
	};

	u32 write_memdump(const std::filesystem::path& stem, const std::vector<std::pair<u64, u64>>* only = nullptr);
	bool restore_checkpoint_memory_leased(rollback_engine& engine, ppu_thread& ppu, const checkpoint_voice_lease& voice_lease,
		ring_entry& entry, u32 from, auto&& apply_undo, checkpoint_restore_options options, checkpoint_restore_result& result);
	bool restore_checkpoint_memory(rollback_engine& engine, ppu_thread& ppu, ring_entry& entry, u32 from, auto&& apply_undo,
		checkpoint_restore_options options, checkpoint_restore_result& result);
} // namespace pbd::session_runtime
