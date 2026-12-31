#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_memory.h"
#include "Emu/PBD/core/rollback/pbd_correction_records.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/Cell/lv2/sys_mutex.h"
#include "Emu/IdManager.h"

#include <shared_mutex>

namespace pbd::session_runtime
{
	bool read_pages(const std::vector<u32>& pages, std::vector<u8>& out) noexcept
	{
		try
		{
			out.resize(pages.size() * 4096ull);
		}
		catch (const std::bad_alloc&)
		{
			return false;
		}
		for (usz i = 0; i < pages.size(); i++)
			if (!pbd::guest_memory::access(pages[i], out.data() + i * 4096, 4096, false))
				return false;
		return true;
	}

	bool checkpoint_memory_writer::write_pages_voice_guarded(ppu_thread& ppu, const std::vector<u32>& pages, std::vector<u8>& image, u64& written) noexcept
	{
		if (!pbd::fn_hook::voice_restore_begin(ppu))
			return false;
		struct release
		{
			~release()
			{
				pbd::fn_hook::voice_restore_end();
			}
		} lease;
		return write_pages_except(pages, image, written);
	}

	std::string checkpoint_memory_writer::byte_differences(
		const std::vector<u32>& pages, const std::vector<u8>& a, const std::vector<u8>& b, u64& count, u64& excluded_count, bool list) noexcept
	{
		std::string spans;
		u32 listed = 0;
		for (usz i = 0; i < pages.size(); i++)
		{
			for (u32 o = 0; o < 4096; o++)
			{
				if (a[i * 4096 + o] == b[i * 4096 + o])
					continue;
				if (policy.excluded_at(i, o))
				{
					excluded_count++;
					continue;
				}
				u32 s = o;
				while (o + 1 < 4096 && a[i * 4096 + o + 1] != b[i * 4096 + o + 1] && !policy.excluded_at(i, o + 1))
					o++;
				count += o + 1 - s;
				if (list && listed++ < 4096)
				{
					try
					{
						correction_journal::append_row(spans, std::array<u32, 2>{pages[i] + s, o + 1 - s});
					}
					catch (...)
					{
						// A missing listing must not hide a difference from strict readback.
						spans.clear();
						list = false;
					}
				}
			}
		}
		return spans;
	}

	restore_locks::sample busy_guest_locks() noexcept
	{
		restore_locks::sample busy{};
		for (u32 address : game_address::lwmutexes)
		{
			std::array<be_t<u32>, 2> w{};
			const bool read = pbd::guest_memory::access(address, w.data(), sizeof(w), false);
			if (!read || w[0] != 0xffffffffu || w[1] != 0u)
				busy.rows[busy.count++] = {address, read ? u32{w[0]} : 0u, read ? u32{w[1]} : 0u};
		}
		// The reference keeps the mutex alive here even if another guest thread destroys it meanwhile.
		const auto mutex = idm::get_unlocked<lv2_obj, lv2_mutex>(draw_signal_mutex_id);
		lv2_mutex::control_data_t control{};
		bool settled = false; // Not while a thread is in the middle of taking or releasing it.
		if (mutex)
		{
			const std::shared_lock host(mutex->mutex, std::try_to_lock);
			settled = host.owns_lock();
			control = mutex->control.load();
		}
		if (!settled || control.owner || control.sq)
			busy.rows[busy.count++] = {draw_signal_mutex_id, control.owner, control.sq ? 1u : 0u};
		return busy;
	}
} // namespace pbd::session_runtime
