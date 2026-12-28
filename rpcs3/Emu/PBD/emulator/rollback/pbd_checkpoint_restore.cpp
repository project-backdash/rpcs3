#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_restore.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_memory.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/RSX/RSXThread.h"

#include <chrono>

namespace
{
	// No guest thread claims a voice while this lives.
	class checkpoint_voice_lease
	{
	public:
		explicit checkpoint_voice_lease(ppu_thread& owner) noexcept
			: m_acquired(pbd::fn_hook::voice_restore_begin(owner)) {}
		~checkpoint_voice_lease() noexcept
		{
			if (m_acquired)
				pbd::fn_hook::voice_restore_end();
		}
		checkpoint_voice_lease(const checkpoint_voice_lease&) = delete;
		checkpoint_voice_lease& operator=(const checkpoint_voice_lease&) = delete;
		explicit operator bool() const noexcept
		{
			return m_acquired;
		}

	private:
		bool m_acquired;
	};
} // namespace

// A correction and a takeover restore through here, so both check the voices, write the undo pages, the static pages and
// the registers in the same order.
bool pbd::session_runtime::restore_checkpoint_memory(rollback_engine& engine, ppu_thread& ppu, ring_entry& entry, u32 from,
	const std::function<bool()>& apply_undo, checkpoint_restore_options options, checkpoint_restore_result& result)
{
	auto& checkpoint = engine.checkpoint;
	auto& pacing = engine.pacing;
	const checkpoint_voice_lease voice_lease(ppu);
	if (!voice_lease)
	{
		result.voice_refused = true;
		return false;
	}
	if (!pbd::fn_hook::voice_restore_history_ok(entry.voice_checkpoint_token, entry.index, from))
	{
		result.voice_history_refused = true;
		return false;
	}
	const auto rewind = [&]
	{
		const auto begin = session_clock::now();
		if (options.count_present_restore && rsx::get_current_renderer() && rsx::get_current_renderer()->ctrl)
		{
			pacing.restores_started.fetch_add(1, std::memory_order_acq_rel);
			result.restore_counted = true;
		}
		result.started = true;
		result.undo_ok = apply_undo();
		if (result.undo_ok)
			result.write_ok = checkpoint.memory.write_pages_except(checkpoint.pages.addresses(), entry.pages, result.written);
		result.rewind_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
	};
	if (!diagnostic_hooks::restore_suspended(engine, ppu, rewind, result))
		rewind();
	if (!result.undo_ok || !result.write_ok)
	{
		if (result.restore_counted)
			pacing.restores_started.fetch_sub(1, std::memory_order_acq_rel);
		return false;
	}
	if (options.readback)
	{
		std::vector<u8> bytes;
		const auto begin = session_clock::now();
		result.readback_ok = read_pages(checkpoint.pages.addresses(), bytes);
		if (result.readback_ok)
			result.readback_spans =
				checkpoint.memory.byte_differences(checkpoint.pages.addresses(), entry.pages, bytes, result.readback_diff, result.readback_excluded);
		result.readback_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
	}
	write_context(ppu, entry.context);
	return !options.strict_readback || (result.readback_ok && result.readback_spans.empty());
}
