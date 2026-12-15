#pragma once

namespace pbd::session_runtime
{
	// Write-fault capture: the first write of an armed page in a tick saves the page into that tick's ring entry, or into the
	// takeover anchor's journal.
	struct undo_capture
	{
		rollback_engine& engine;
		replay_playback& playback;

		// Whether an armed page has anywhere to go: a correction ring, or an anchor's journal while one is armed.
		bool capturing() const noexcept
		{
			return !engine.checkpoint.ring.empty() || playback.takeover.fault_armed;
		}

		void store(ppu_thread&, u64 address, u32 bytes) noexcept
		{
			if (!engine.undo.ready || !bytes)
				return;
			// Every table below has one bit per page of the guest's 4 GiB.
			if (address + bytes > (u64{1} << 32))
				return; // The interpreter faults on this store itself.
			// Reservation stores write through the sudo alias and interpreter stores report before writing: an armed page in the
			// reported span is captured here exactly as a fault would capture it.
			for (u64 page = address & ~u64{4095}; page < address + bytes; page += 4096)
			{
				const u32 p = static_cast<u32>(page >> 12);
				if (((g_pbd_fault_bits[p >> 6] >> (p & 63)) & 1) && capturing())
					write_fault(p);
			}
		}

		bool write_fault(u32 p) noexcept
		{
			fault_guard guard(engine.fault.lock);
			if (!((g_pbd_fault_bits[p >> 6] >> (p & 63)) & 1))
				return true; // Another thread captured and unprotected this page meanwhile: retry the store.
			const auto begin = session_clock::now();
			const u32 page = p << 12;
			ring_entry* entry = engine.checkpoint.ring.empty() ? nullptr : &engine.checkpoint.ring[engine.undo.tick % engine.checkpoint.ring.size()];
			const auto cpu = get_current_cpu_thread();
			const bool owner = cpu && cpu->id == pbd::supported_game::main_ppu_id;
			const bool first_foreign = !((engine.fault.foreign_page_bits[p >> 6] >> (p & 63)) & 1);
			capture_ring_page(entry, owner, cpu, page);
			// A takeover journal keeps the first owner-written preimage after T. Re-arming every boundary can fault the same page again;
			// the map deliberately retains the earliest copy so restoring it equals applying a long undo ring newest-to-oldest.
			capture_takeover_page(owner, page);
			// Replay rewind: the newest checkpoint's journal keeps the first owner write of each page since that checkpoint. Only the
			// owner thread writes this list (here and at its boundary), so it needs no lock beyond this handler's.
			capture_rewind_page(owner, page);
			if (!owner)
			{
				// Guest CPU ids identify PPU/SPU writers; host-only writers retain their native thread id.
				engine.foreign_writes.record(cpu ? cpu->id : thread_ctrl::get_tid(), page, cpu != nullptr);
				if (entry && entry->foreign_pages.size() < engine.undo.max_pages)
					entry->foreign_pages.push_back(page);
				if (first_foreign)
				{
					engine.fault.foreign_page_bits[p >> 6] |= u64{1} << (p & 63);
					engine.fault.foreign_pages++;
				}
				engine.fault.foreign++;
			}
			utils::memory_protect(vm::g_base_addr + page, 4096, utils::protection::rw);
			g_pbd_fault_bits[p >> 6] &= ~(u64{1} << (p & 63));
			engine.fault.disarmed.push_back(p);
			engine.fault.events++;
			engine.fault.capture_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
			return true;
		}

		void capture_ring_page(ring_entry* entry, bool owner, auto* cpu, u32 page)
		{
			if (entry && (owner || engine.fault.capture_foreign))
			{
				if (entry->undo_pages.size() >= engine.undo.max_pages)
				{
					if (!entry->undo_overflow)
						engine.undo.overflows++;
					entry->undo_overflow = true;
				}
				else
				{
					const usz offset = entry->undo_bytes.size();
					entry->undo_bytes.resize(offset + 4096);
					std::memcpy(entry->undo_bytes.data() + offset, vm::g_sudo_addr + page, 4096);
					entry->undo_pages.push_back(page);
					entry->undo_pcs.push_back(owner ? static_cast<u32>(static_cast<ppu_thread*>(cpu)->cia) : 0xffffffffu);
					entry->undo_lrs.push_back(owner ? static_cast<u32>(static_cast<ppu_thread*>(cpu)->lr) : cpu ? cpu->id :
																												  0u);
					engine.undo.saves++;
					engine.fault.captures++;
				}
			}
		}

		void capture_takeover_page(bool owner, u32 page)
		{
			if (owner && playback.replay.takeover_fast && playback.takeover.keyframe.valid)
			{
				auto& a = playback.takeover.keyframe;
				if (!a.journal_index.count(page))
				{
					if (a.journal_pages.size() >= 4096)
						a.overflow = true;
					else
					{
						const usz slot = a.journal_pages.size();
						a.journal_index.emplace(page, slot);
						a.journal_pages.push_back(page);
						a.journal_bytes.resize((slot + 1) * 4096ull);
						std::memcpy(a.journal_bytes.data() + slot * 4096ull, vm::g_sudo_addr + page, 4096);
						engine.fault.captures++;
					}
				}
			}
		}

		void capture_rewind_page(bool owner, u32 page)
		{
			if (owner && playback.rewind.enabled && !playback.rewind.points.empty())
			{
				auto& a = playback.rewind.points.back()->anchor;
				if (!a.overflow && !a.journal_index.count(page))
				{
					try
					{
						if (a.journal_pages.size() >= 4096)
							a.overflow = true;
						else
						{
							const usz slot = a.journal_pages.size();
							a.journal_bytes.resize((slot + 1) * 4096ull);
							std::memcpy(a.journal_bytes.data() + slot * 4096ull, vm::g_sudo_addr + page, 4096);
							a.journal_pages.push_back(page);
							a.journal_index.emplace(page, slot);
						}
					}
					catch (...)
					{
						a.overflow = true;
					}
				}
			}
		}
	};
} // namespace pbd::session_runtime
