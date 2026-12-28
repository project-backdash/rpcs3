#pragma once

// What the game's main thread tells the record writer about its callback: whether it is inside, and its newest boundary.

#include "util/types.hpp"

#include <atomic>

namespace pbd::session_runtime
{
	// Only the boundary owner publishes these facts; the writer reads this snapshot without walking owner history.
	struct boundary_diagnostic
	{
		u64 generation = 0, sequence = 0;
		u32 next_index = 0, correction_at = 0, correction_depth = 0;
		bool reexecution_active = false;
		u32 segment = 0, segment_index = 0, matches = 0;
		u32 gate_segment = 0, ready = 0, through = 0;
		bool in_match = false, gate_open = false;
	};

	// Whether the game's main thread is inside the session's callback, and when it was last seen there. That thread writes
	// this; the record writer's freeze probe and the end of the run read it. Times count from the session's origin.
	class callback_presence
	{
	public:
		void enter() noexcept
		{
			m_inside.store(true);
		}
		void entered_at(u64 now_ns) noexcept
		{
			m_entry_ns = now_ns;
			m_last_ns.store(now_ns | 1, std::memory_order_relaxed);
		}
		// The time first, because a reader asks inside() before last_ns().
		void leave(u64 now_ns) noexcept
		{
			m_last_ns.store(now_ns | 1, std::memory_order_relaxed);
			release();
		}
		// Leaves without a new time.
		void release() noexcept
		{
			m_inside.store(false);
		}
		bool inside() const noexcept
		{
			return m_inside.load();
		}
		// Zero before the first callback.
		u64 last_ns() const noexcept
		{
			return m_last_ns.load();
		}
		// For the main thread alone, so that nothing in the callback reads the clock a second time.
		u64 entry_ns() const noexcept
		{
			return m_entry_ns;
		}

		// The in-game menu holds a boundary on purpose and says each time it has looked at its input; zero once it is closed.
		void menu_polled(u64 now_ns) noexcept
		{
			m_menu_poll_ns.store(now_ns | 1);
		}
		void menu_closed() noexcept
		{
			m_menu_poll_ns.store(0);
		}
		u64 menu_poll_ns() const noexcept
		{
			return m_menu_poll_ns.load();
		}

	private:
		std::atomic<bool> m_inside{false};
		std::atomic<u64> m_last_ns{0}, m_menu_poll_ns{0};
		u64 m_entry_ns = 0;
	};
} // namespace pbd::session_runtime
