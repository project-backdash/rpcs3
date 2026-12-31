#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_write_capture.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/RSX/RSXThread.h"

// Capture first writes through the base mapping; unprotected aliases do not fault.
std::atomic<bool> g_pbd_fault_capture_active{false};

alignas(64) std::atomic<u64> g_pbd_fault_bits[16384]{};

namespace pbd::session_runtime
{
	namespace
	{
		bool candidate_address(u64 page) noexcept
		{
			// Main memory, user blocks and the stack. Video memory (RSX local mirror) and the SPU areas are never armed.
			return page >= 0x10000 && page < 0xE0000000ull && !(page >= 0xC0000000ull && page < 0xD0000000ull);
		}

		u64 ns_since(session_clock::time_point begin) noexcept
		{
			return std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
		}
	} // namespace

	void write_capture::prepare(std::span<ring_entry> ring, std::span<const u32> checkpoint_pages, u32 max_pages)
	{
		m_max_pages = max_pages;
		for (auto& entry : ring)
		{
			entry.undo_pages.reserve(max_pages);
			entry.undo_pcs.reserve(max_pages);
			entry.undo_lrs.reserve(max_pages);
			entry.undo_bytes.reserve(max_pages * 4096ull);
			entry.foreign_pages.reserve(max_pages);
		}
		m_never_armed.reset();
		for (const u32 page : checkpoint_pages)
			m_never_armed.add(page >> 12);
		m_foreign_first.reset();
		m_released.prepare();
		m_added.remaps.reserve(max_remaps);
		m_taken.remaps.reserve(max_remaps);
	}

	void write_capture::begin_tick(u32 index, ring_entry* journal, bool capture, tick_sample& tick)
	{
		change_tick(index, journal, [&]
			{
				if (capture)
				{
					tick.faults = static_cast<u32>(m_counts.events - m_events_mark);
					tick.fault_ns = m_counts.capture_ns - m_capture_ns_mark;
					m_events_mark = m_counts.events;
					m_capture_ns_mark = m_counts.capture_ns;
					protect_pages();
				}
				else if (m_armed)
				{
					release_all();
				}
				std::swap(m_added, m_taken);
			});
	}

	u64 write_capture::resume_tick(u32 index, ring_entry* journal)
	{
		u64 ns = 0;
		change_tick(index, journal, [&]
			{
				const auto begin = session_clock::now();
				protect_pages();
				ns = ns_since(begin);
			});
		return ns;
	}

	void write_capture::release() noexcept
	{
		if (!m_armed)
			return;
		capture_guard guard(m_lock);
		release_all();
	}

	// The limit of a correction: only the first write to a page in a tick faults, so it decides for the writes after it.
	// - Another thread writes first: the page is released without a copy. Neither that write nor the owner's own later
	//   stores to the page in that tick are undone. Saving the page would also undo the other thread's bytes under it,
	//   and the game's music decoder then reads broken data.
	// - The owner writes first: the page is saved. A later write of another thread to it in that tick is not seen, and
	//   the undo puts the whole saved page back except the excluded ranges, so it takes that thread's bytes back too.
	// A page the owner needs undone although other threads write it belongs in the static set, which every boundary
	// copies whole; bytes that must stay belong in the exclusions. The journal names the pages to look at: a page in
	// both undo_pages and undo_foreign_pages of a correction had writers on both sides, fault_foreign counts the first
	// order, and fault_shared counts the owner's first writes to pages another thread wrote first in an earlier tick.
	void write_capture::save_page(ring_entry& journal, cpu_thread* cpu, u32 page) noexcept
	{
		if (journal.undo_pages.size() >= m_max_pages)
		{
			if (!journal.undo_overflow)
				m_counts.overflows++;
			journal.undo_overflow = true;
			return;
		}
		// prepare() reserved room for m_max_pages, so nothing here allocates inside the fault handler.
		const u8* const bytes = vm::g_sudo_addr + page;
		journal.undo_bytes.insert(journal.undo_bytes.end(), bytes, bytes + 4096);
		journal.undo_pages.push_back(page);
		if (is_owner(cpu))
		{
			const auto& ppu = static_cast<const ppu_thread&>(*cpu);
			journal.undo_pcs.push_back(static_cast<u32>(ppu.cia));
			journal.undo_lrs.push_back(static_cast<u32>(ppu.lr));
		}
		else
		{
			journal.undo_pcs.push_back(0xffffffffu);
			journal.undo_lrs.push_back(cpu ? cpu->id : 0u);
		}
		m_counts.saves++;
		m_counts.captures++;
	}

	void write_capture::note_foreign_write(ring_entry* journal, cpu_thread* cpu, u32 p) noexcept
	{
		const u32 page = p << 12;
		// Guest CPU ids identify PPU/SPU writers; host-only writers retain their native thread id.
		m_foreign.record(cpu ? cpu->id : thread_ctrl::get_tid(), page, cpu != nullptr);
		if (journal && journal->foreign_pages.size() < m_max_pages)
			journal->foreign_pages.push_back(page);
		if (!m_foreign_first.has(p))
		{
			m_foreign_first.add(p);
			m_counts.foreign_pages++;
		}
		m_counts.foreign++;
	}

	void write_capture::make_writable(u32 p) noexcept
	{
		utils::memory_protect(vm::g_base_addr + (u64{p} << 12), 4096, utils::protection::rw);
		g_pbd_fault_bits[p >> 6].fetch_and(~(u64{1} << (p & 63)), std::memory_order_release);
		m_released.add(p);
	}

	void write_capture::remapped(u32 address, u32 size, bool writable) noexcept
	{
		capture_guard guard(m_lock);
		if (!m_armed)
			return;
		// The thread that changes the mapping waits in here with the memory lock held, so nothing allocates or formats.
		const auto begin = session_clock::now();
		u32 armed = 0, run = 0; // Pages protected again, and those still to protect right before p.
		const auto arm_run = [&](u32 p)
		{
			if (run)
				change_protection(p - run, p - 1, utils::protection::ro, true);
			armed += std::exchange(run, 0);
		};
		const u32 first = address >> 12, last = static_cast<u32>((u64{address} + size + 4095) >> 12);
		for (u32 p = first; p < last; p++)
		{
			// The mapping change replaced the host protection.
			g_pbd_fault_bits[p >> 6].fetch_and(~(u64{1} << (p & 63)), std::memory_order_release);
			if (writable && candidate_address(u64{p} << 12) && may_arm(p))
				run++;
			else
				arm_run(p);
		}
		arm_run(last);
		m_counts.arm_ns += ns_since(begin);
		m_counts.remaps++;
		m_counts.last_remap_tick = m_tick;
		if (m_added.remaps.size() < m_added.remaps.capacity())
			m_added.remaps.push_back({m_tick, address, size, armed, writable});
	}

	void write_capture::clear(ring_entry& journal) noexcept
	{
		journal.undo_pages.clear();
		journal.undo_pcs.clear();
		journal.undo_lrs.clear();
		journal.undo_bytes.clear();
		journal.undo_overflow = false;
		journal.foreign_pages.clear();
	}

	void write_capture::protect_pages() noexcept
	{
		if (m_armed)
			protect_released();
		else
			protect_all();
	}

	void write_capture::protect_all() noexcept
	{
		mark_never_armed();
		// Active before the pages are looked at: a mapping change that comes now waits for the lock. One that found no capture
		// yet has changed its page flags already (pbd_tick_pages_remapped), so the scan below sees them. A fault on an armed
		// page must never reach the guest page-fault path either.
		g_pbd_fault_capture_active.store(true, std::memory_order_seq_cst);
		std::atomic_thread_fence(std::memory_order_seq_cst);
		// Before the first protection no page has been released. This list already fits the entire guest.
		auto& pages = m_released.restart();
		armable_pages(pages);
		// The journal alone needs a copy after the fault handler takes the list back.
		m_added.armed_pages.clear();
		pbd::try_optional([&] { m_added.armed_pages = pages; });
		// From here another thread that writes waits for the lock, so its holder no longer allocates or formats anything.
		change_protection(pages, true);
		m_counts.armed_pages = pages.size();
		m_armed = true;
		pages.clear();
	}

	void write_capture::protect_released() noexcept
	{
		auto& pages = m_released.in_order();
		std::erase_if(pages, [&](u32 p)
			{
				return !may_arm(p) || !vm::check_addr(p << 12, vm::page_writable);
			});
		change_protection(pages, true);
		pages.clear();
	}

	void write_capture::release_all() noexcept
	{
		auto& pages = m_released.restart();
		for (u32 word = 0; word < 16384; word++)
			for (u64 bits = g_pbd_fault_bits[word].load(std::memory_order_relaxed); bits; bits &= bits - 1)
				pages.push_back(word * 64 + static_cast<u32>(std::countr_zero(bits)));
		change_protection(pages, false);
		pages.clear();
		m_armed = false;
		g_pbd_fault_capture_active.store(false, std::memory_order_release);
	}

	// `pages` in order, each once. Contiguous runs with one target protection take one call.
	void write_capture::change_protection(std::vector<u32>& pages, bool arm) noexcept
	{
		const auto begin = session_clock::now();
		const auto target = [&](u32 p) -> utils::protection
		{
			if (arm)
				return utils::protection::ro;
			const u32 address = p << 12;
			return vm::check_addr(address, vm::page_writable) ? utils::protection::rw : vm::check_addr(address, vm::page_readable) ? utils::protection::ro :
			                                                                                                                         utils::protection::no;
		};
		for (usz i = 0; i < pages.size();)
		{
			const auto protection = target(pages[i]);
			usz j = i + 1;
			while (j < pages.size() && pages[j] == pages[j - 1] + 1 && target(pages[j]) == protection)
				j++;
			change_protection(pages[i], pages[j - 1], protection, arm);
			i = j;
		}
		m_counts.arm_ns += ns_since(begin);
	}

	// The pages first to last, both included, with one target protection.
	void write_capture::change_protection(u32 first, u32 last, utils::protection protection, bool arm) noexcept
	{
		protect_run(g_pbd_fault_bits, first, last, arm, [&]
			{
				utils::memory_protect(vm::g_base_addr + (u64{first} << 12), usz{last - first + 1} * 4096, protection);
			});
		m_counts.arm_calls++;
	}

	// The renderer's pages and the denied spans are never armed. They are marked once: the renderer, its IO map and the deny
	// list stay the same for the whole run.
	void write_capture::mark_never_armed() noexcept
	{
		const auto mark = [&](u64 page)
		{
			if (page < (u64{1} << 32))
				m_never_armed.add(static_cast<u32>(page >> 12));
		};
		const auto io_allowed = [&](u64 page)
		{
			return std::any_of(rules.armed_io_spans.begin(), rules.armed_io_spans.end(), [&](const auto& span)
				{
					return page >= span.first && page < span.second;
				});
		};
		if (const auto render = rsx::get_current_renderer())
		{
			render->for_each_context([&](rsx::context* ctx)
				{
					mark(ctx->fw.label_addr & ~u32{4095});
				});
			mark(render->dma_address & ~u32{4095});
			if (render->ctrl)
				for (const u32 offset : {render->ctrl->get.load(), render->ctrl->put.load()})
				{
					const u32 ea = render->iomap_table.get_addr(offset);
					if (ea != umax)
						for (u64 page = ea & ~u32{0xfffff}; page < (ea & ~u64{0xfffff}) + 0x100000; page += 4096)
							mark(page);
				}
			if (!rules.admit_rsx_io)
				for (u64 mb = 0; mb < 4096; mb++)
					if (render->iomap_table.io[mb] != umax)
						for (u64 page = mb << 20; page < (mb << 20) + 0x100000; page += 4096)
							if (!io_allowed(page))
								mark(page);
		}
		for (const auto& [begin, end] : rules.deny)
			for (u64 page = begin & ~u64{4095}; page < end; page += 4096)
				mark(page);
	}

	void write_capture::armable_pages(std::vector<u32>& pages) const noexcept
	{
		for (u64 address = 0x10000; address < 0xE0000000ull; address += 4096)
		{
			const u32 p = static_cast<u32>(address >> 12);
			if (candidate_address(address) && may_arm(p) && vm::check_addr(static_cast<u32>(address), vm::page_writable))
				pages.push_back(p);
		}
	}

	bool write_capture::may_arm(u32 page) const noexcept
	{
		return !m_never_armed.has(page) && !foreign_stack(u64{page} << 12);
	}

	// Other threads' stacks are never armed: their first writes are never captured, so arming would only cost faults and
	// re-protect calls.
	bool write_capture::foreign_stack(u64 address) const noexcept
	{
		return m_owner_stack_end && address >= 0xD0000000ull && !(address >= m_owner_stack_begin && address < m_owner_stack_end);
	}
} // namespace pbd::session_runtime
