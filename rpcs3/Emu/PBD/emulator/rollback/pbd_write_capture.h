#pragma once

// The first write to each page in a tick. At a boundary the owner thread makes the game's pages read-only; a write to one
// then stops in the fault handler, which keeps the page as it was and makes it writable again.
// See docs/design/rollback-memory.md, "Catching the other writes".

#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/PBD/core/rollback/pbd_correction_records.h"
#include "Emu/PBD/core/session/pbd_foreign_writes.h"
#include "Emu/PBD/core/session/pbd_stall_metrics.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_capture.h"
#include "util/vm.hpp"

#include <algorithm>
#include <atomic>
#include <span>
#include <vector>

namespace pbd::test
{
	struct local_fight_fixture;
}

namespace pbd::session_runtime
{
	// Held while a page changes hands between the game and the capture. A thread that already holds it must not take it again.
	struct capture_guard
	{
		std::atomic<bool>& lock;
		explicit capture_guard(std::atomic<bool>& l) noexcept
			: lock(l)
		{
			pbd::stall_metrics::scope measure_wait("fault_capture_lock_wait", 0, 0, true, 1'000'000, pbd::stall_metrics::sampling::elapsed);
			for (bool expected = false; !lock.compare_exchange_weak(expected, true, std::memory_order_acquire); expected = false)
				std::this_thread::yield();
		}
		// A copy would release the lock a second time, while another thread may hold it.
		capture_guard(const capture_guard&) = delete;
		capture_guard& operator=(const capture_guard&) = delete;
		~capture_guard() noexcept
		{
			lock.store(false, std::memory_order_release);
		}
	};

	// One bit for each page of the guest's 4 GiB, by page number (address >> 12).
	struct page_bits
	{
		std::vector<u64> words;

		void reset()
		{
			words.assign(1u << 14, 0);
		}
		bool has(u32 page) const noexcept
		{
			return (words[page >> 6] >> (page & 63)) & 1;
		}
		void add(u32 page) noexcept
		{
			words[page >> 6] |= u64{1} << (page & 63);
		}
	};

	// The pages that a write has made writable since the last boundary, each once, so that the next boundary protects them
	// again. The fault handler adds to it and must not allocate; every page of the guest fits.
	class released_pages
	{
	public:
		void prepare()
		{
			m_pages.reserve(1u << 20);
			m_known.reset();
		}
		void add(u32 page) noexcept
		{
			if (m_known.has(page))
				return;
			m_known.add(page);
			m_pages.push_back(page);
		}
		// All of them in order. The caller clears the list when it is done with them.
		std::vector<u32>& in_order() noexcept
		{
			for (const u32 page : m_pages)
				m_known.words[page >> 6] = 0;
			std::sort(m_pages.begin(), m_pages.end());
			return m_pages;
		}
		// Forgets them. The empty list lends its room to a caller that must not allocate, and is cleared again after that.
		std::vector<u32>& restart() noexcept
		{
			std::fill(m_known.words.begin(), m_known.words.end(), 0);
			m_pages.clear();
			return m_pages;
		}

	private:
		std::vector<u32> m_pages;
		page_bits m_known;
	};

	class write_capture
	{
	public:
		// Which pages are protected and whose writes are saved: set before the first tick, then left alone.
		struct page_rules
		{
			std::vector<std::pair<u64, u64>> deny; // Spans never protected: the compiled list, or a diagnostic PBD_TICK_UNDO_DENY.
			// PBD_TICK_UNDO_ADMIT_IO_SPANS = hex "lo-hi,lo-hi" (end exclusive): RSX-IO mapped heap inside these spans IS protected
			// although the rest of the IO map is refused; protecting the whole heap freezes the game.
			std::vector<std::pair<u64, u64>> armed_io_spans;
			// A diagnostic build's PBD_TICK_UNDO_ADMIT protects every RSX-IO page, or also saves what another thread writes first.
			bool admit_rsx_io = false, capture_foreign = false;
		} rules;

		struct totals
		{
			u64 saves = 0, overflows = 0;
			u64 captures = 0, foreign = 0, foreign_pages = 0, events = 0, capture_ns = 0;
			// The owner's first writes to pages that another thread wrote first in an earlier tick. Such a page has writers
			// on both sides, so its undo can take back bytes of the other thread.
			u64 shared = 0;
			u64 armed_pages = 0, arm_calls = 0, arm_ns = 0, remaps = 0;
			u32 last_remap_tick = 0;

			// Whether the memory map changed after the checkpoint of this tick.
			bool remapped_since(u32 checkpoint_tick) const noexcept
			{
				return remaps && last_remap_tick >= checkpoint_tick;
			}
		};

		// What a boundary records of the capture. A mapping change can come from any thread and is added under the lock, so the
		// room for it is reserved before play. A tick with more changes keeps the first; totals::remaps has all.
		struct notes
		{
			std::vector<u32> armed_pages; // All of them, when the owner has just protected every page.
			std::vector<correction_journal::remap_record> remaps;
		};
		static constexpr usz max_remaps = 256;

		// Makes room for `max_pages` pages a tick in every entry of the ring. The pages that a checkpoint copies whole are
		// never protected.
		void prepare(std::span<ring_entry> ring, std::span<const u32> checkpoint_pages, u32 max_pages);
		void set_owner_stack(u32 begin, u32 size) noexcept
		{
			if (m_owner_stack_end)
				return;
			m_owner_stack_begin = begin;
			m_owner_stack_end = begin + size;
		}

		// The owner starts tick `index`: its journal, in a run that has a ring, is empty, and every page that may be protected
		// is. Without `capture` none is. `tick` gets the faults since the last start.
		void begin_tick(u32 index, ring_entry* journal, bool capture, tick_sample& tick);
		// The owner is back at the start of tick `index`, which runs again. Returns the nanoseconds that the protection took.
		u64 resume_tick(u32 index, ring_entry* journal);
		// Makes every page writable again.
		void release() noexcept;
		// Whether pages are protected now; the owner asks.
		bool armed() const noexcept
		{
			return m_armed;
		}
		// What the last boundary added. The owner writes and clears it after begin_tick().
		notes& boundary_notes() noexcept
		{
			return m_taken;
		}

		// The first write to page `p` since it was protected, by the guest thread `cpu` or, when null, by a host thread. Keeps
		// the page and makes it writable. `keep(owner, page)` keeps it for the replay's own checkpoints as well, and says
		// whether that saved a page.
		void take_write(u32 p, cpu_thread* cpu, std::span<ring_entry> ring, auto keep) noexcept
		{
			capture_guard guard(m_lock);
			if (!pbd_fault_page_armed(p))
				return; // Another thread captured and unprotected this page meanwhile.
			const auto begin = session_clock::now();
			const u32 page = p << 12;
			const bool owner = is_owner(cpu);
			ring_entry* const journal = ring.empty() ? nullptr : &ring[m_tick % ring.size()];
			if (journal && (owner || rules.capture_foreign))
				save_page(*journal, cpu, page);
			if (keep(owner, page))
				m_counts.captures++;
			if (!owner)
				note_foreign_write(journal, cpu, p);
			else if (m_foreign_first.has(p))
				m_counts.shared++;
			make_writable(p);
			m_counts.events++;
			m_counts.capture_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
		}
		void save_page(ring_entry& journal, cpu_thread* cpu, u32 page) noexcept;

		// A map, an unmap or a change of protection replaced the host protection of these pages. Any thread may report it.
		void remapped(u32 address, u32 size, bool writable) noexcept;

		totals counts() noexcept
		{
			// Copy one complete update and let the writer continue while the caller formats the row.
			capture_guard guard(m_lock);
			return m_counts;
		}

		// The first writes of other threads in the current match.
		void start_match() noexcept
		{
			capture_guard guard(m_lock);
			m_foreign.start();
		}
		pbd::foreign_writes::snapshot finish_match() noexcept
		{
			capture_guard guard(m_lock);
			return m_foreign.finish();
		}
		const pbd::foreign_writes::counter& foreign() const noexcept
		{
			return m_foreign;
		}

		// Marks the pages first to last, both included, in `bits` as belonging to the capture (`arm`) or not, and runs
		// `protect`, which changes their protection. The handler must see that they belong to it for the entire time a write
		// can fault.
		static void protect_run(std::atomic<u64>* bits, u32 first, u32 last, bool arm, auto protect) noexcept
		{
			if (!arm)
				protect();
			for (u32 word = first >> 6; word <= (last >> 6); ++word)
			{
				u64 mask = ~u64{0};
				if (word == (first >> 6))
					mask &= ~u64{0} << (first & 63);
				if (word == (last >> 6))
					mask &= ~u64{0} >> (63 - (last & 63));
				if (arm)
					bits[word].fetch_or(mask, std::memory_order_release);
				else
					bits[word].fetch_and(~mask, std::memory_order_release);
			}
			if (arm)
				protect();
		}

	private:
		friend struct pbd::test::local_fight_fixture;

		static bool is_owner(const cpu_thread* cpu) noexcept
		{
			return cpu && cpu->id == pbd::supported_game::main_ppu_id;
		}

		// The rest runs with the lock held, across the bits and the protection, the system calls included, so another thread
		// that faults meanwhile waits for all of it. The fault handler changes the same two things for its page and adds it to
		// the released pages. Let in between, it could clear the bit of a page that is then protected, and the next write
		// there would reach the guest as an access violation.

		// A write of another thread must find the journal and the protections of the same tick.
		void change_tick(u32 index, ring_entry* journal, auto protect)
		{
			capture_guard guard(m_lock);
			if (journal)
				clear(*journal);
			m_tick = index;
			protect();
		}
		static void clear(ring_entry& journal) noexcept;

		void protect_pages() noexcept;
		void protect_all() noexcept;
		void protect_released() noexcept;
		void release_all() noexcept;
		void change_protection(std::vector<u32>& pages, bool arm) noexcept;
		void change_protection(u32 first, u32 last, utils::protection protection, bool arm) noexcept;

		void mark_never_armed() noexcept;
		void armable_pages(std::vector<u32>& pages) const noexcept;
		bool may_arm(u32 page) const noexcept;
		bool foreign_stack(u64 address) const noexcept;

		void note_foreign_write(ring_entry* journal, cpu_thread* cpu, u32 p) noexcept;
		void make_writable(u32 p) noexcept;

		std::atomic<bool> m_lock{false};
		bool m_armed = false;
		u32 m_tick = 0, m_max_pages = 0;
		u32 m_owner_stack_begin = 0, m_owner_stack_end = 0;
		page_bits m_never_armed; // The pages a checkpoint copies whole, those the RSX uses, and the denied spans.
		// Pages that another thread wrote first in any tick so far, so that totals::foreign_pages counts each once. A tick's
		// own pages are in its ring_entry; save_page says what is not undone on them.
		page_bits m_foreign_first;
		released_pages m_released;
		notes m_added, m_taken;
		totals m_counts;
		u64 m_events_mark = 0, m_capture_ns_mark = 0; // At the last start of a tick.
		pbd::foreign_writes::counter m_foreign;
	};
} // namespace pbd::session_runtime
