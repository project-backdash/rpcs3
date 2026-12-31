#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_restore.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_memory.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/RSX/RSXThread.h"

#include <chrono>

namespace pbd::session_runtime
{
	namespace
	{
		struct checkpoint_host
		{
			checkpoint_restore_target target;
			ppu_thread& ppu;
			ring_entry& entry;
			u32 from;
			const std::function<bool()>& apply_undo;
			bool list;
			checkpoint_restore_result& result;

			// No guest thread claims a voice between lock and unlock.
			bool lock_sound() const noexcept
			{
				return fn_hook::voice_restore_begin(ppu);
			}
			void unlock_sound() const noexcept
			{
				fn_hook::voice_restore_end();
			}
			bool sound_history_ok() const noexcept
			{
				return fn_hook::voice_restore_history_ok(entry.voice_checkpoint_token, entry.index, from);
			}
			void rewind(auto write) const
			{
				const auto timed = [&]
				{
					const auto begin = session_clock::now();
					write();
					result.rewind_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
				};
				if (!target.suspend || !target.suspend(ppu, std::cref(timed), result))
					timed();
			}
			bool count_picture() const
			{
				if (!rsx::get_current_renderer() || !rsx::get_current_renderer()->ctrl)
					return false;
				target.restores_started.fetch_add(1, std::memory_order_acq_rel);
				return true;
			}
			void cancel_picture() const
			{
				target.restores_started.fetch_sub(1, std::memory_order_acq_rel);
			}
			bool undo() const
			{
				return apply_undo();
			}
			bool write_pages() const
			{
				return target.memory.write_pages_except(target.pages, entry.pages, result.written);
			}
			bool read_pages() const
			{
				std::vector<u8> bytes;
				const auto begin = session_clock::now();
				result.readback_ok = session_runtime::read_pages(target.pages, bytes);
				if (result.readback_ok)
					result.readback_spans = target.memory.byte_differences(target.pages, entry.pages, bytes,
						result.readback_diff, result.readback_excluded, list);
				result.readback_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
				return result.matches();
			}
			void write_owner() const
			{
				write_context(ppu, entry.context);
			}
		};
	} // namespace

	// A correction and a takeover restore through here, so both check the voices, write the undo pages, the static pages and
	// the registers in the same order.
	bool restore_checkpoint_memory(checkpoint_restore_target target, ppu_thread& ppu, ring_entry& entry, u32 from,
		const std::function<bool()>& apply_undo, checkpoint_restore_options options, checkpoint_restore_result& result)
	{
		checkpoint_host host{target, ppu, entry, from, apply_undo, !options.strict_readback && target.list_differences, result};
		return pbd::checkpoint::apply(host, options, result);
	}
} // namespace pbd::session_runtime
