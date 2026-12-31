#pragma once

#include "Emu/PBD/emulator/rollback/pbd_rollback_engine.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/replay/pbd_replay_playback.h"

namespace pbd::session_runtime
{
	// A word the session writes in the middle of a tick. pbd::guest_memory::access goes past the page protection, so the page is saved
	// first, as the write fault of a guest store saves it. A bare pbd::guest_memory::access is for writes that a rewind need not undo.
	inline bool write_with_undo(ppu_thread& ppu, u32 address, u32 value) noexcept
	{
		be_t<u32> word = value;
		pbd_tick_undo_store(ppu, address, sizeof(word));
		return pbd::guest_memory::access(address, &word, sizeof(word), true);
	}

	// Who keeps the page that a tick writes for the first time: the tick's entry in the ring, the takeover's anchor or the
	// replay's newest checkpoint.
	struct undo_capture
	{
		write_capture& writes;
		std::span<ring_entry> ring;
		replay_playback& playback;

		void store(u64 address, u32 bytes) noexcept
		{
			if (!writes.armed() || !bytes)
				return;
			// Every table below has one bit per page of the guest's 4 GiB.
			if (address + bytes > (u64{1} << 32))
				return; // The store itself faults.
			// Reservation stores and dcbz write through the sudo alias, so no fault tells of them. They report first, and an
			// armed page in the reported span is captured here exactly as a fault would capture it.
			for (u64 page = address & ~u64{4095}; page < address + bytes; page += 4096)
			{
				const u32 p = static_cast<u32>(page >> 12);
				if (pbd_fault_page_armed(p))
					write_fault(p);
			}
		}

		void write_fault(u32 p) noexcept
		{
			write_fault(p, get_current_cpu_thread());
		}

		// `cpu` is the guest thread that writes, or null for a host thread.
		void write_fault(u32 p, cpu_thread* cpu) noexcept
		{
			writes.take_write(p, cpu, ring, [this](bool owner, u32 page)
				{
					const bool taken = capture_takeover_page(owner, page);
					capture_rewind_page(owner, page);
					return taken;
				});
		}

		bool capture_takeover_page(bool owner, u32 page) noexcept
		{
			return owner && playback.replay.takeover_fast && playback.takeover.keyframe.checkpoint.valid &&
			       playback.takeover.keyframe.journal.capture(page, vm::g_sudo_addr + page);
		}

		void capture_rewind_page(bool owner, u32 page) noexcept
		{
			if (owner && playback.rewind.enabled && !playback.rewind.points.empty())
				playback.rewind.points.back()->anchor.journal.capture(page, vm::g_sudo_addr + page);
		}
	};
} // namespace pbd::session_runtime
