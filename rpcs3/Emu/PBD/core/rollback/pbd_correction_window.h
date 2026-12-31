#pragma once

// Where a correction stands. It goes back from a boundary to the start of an earlier tick and runs the ticks in between
// again: those are its window. The restore of the memory, the inputs and the records belong to others, which ask here.

#include <cassert>
#include <cstdint>

namespace pbd::rollback
{
	class correction_window
	{
	public:
		// The next correction goes back `depth` ticks from boundary `at`. `all_known`: the other player's input for every one
		// of them has arrived, because that boundary runs in lockstep.
		void aim(std::uint32_t at, std::uint32_t depth, bool all_known) noexcept
		{
			assert(depth <= at);
			m_at = at;
			m_depth = depth;
			m_all_known = all_known;
			m_state = state::ready;
		}
		// The game is back at the start of first(), and the window's ticks run again.
		void start() noexcept
		{
			m_state = state::running;
		}
		// The last tick has its input. Its frame goes on to boundary at(), which has not run yet.
		void finish_ticks() noexcept
		{
			m_state = state::closing;
		}
		// At that boundary: true when it ends a window. Only a session that corrects every mismatch it learns of goes on to
		// a next one; a correction that a test forces runs once.
		bool close(bool another) noexcept
		{
			if (m_state != state::closing)
				return false;
			m_state = another ? state::ready : state::done;
			return true;
		}
		// No other correction starts: the restore failed, or a takeover has ended the window itself.
		void stop() noexcept
		{
			m_state = state::done;
		}

		// A correction may start at boundary at().
		bool ready() const noexcept
		{
			return m_state == state::ready;
		}
		// From the restore to the boundary that ends the window.
		bool open() const noexcept
		{
			return m_state == state::running || m_state == state::closing;
		}

		std::uint32_t at() const noexcept
		{
			return m_at;
		}
		std::uint32_t depth() const noexcept
		{
			return m_depth;
		}
		std::uint32_t first() const noexcept
		{
			return m_at - m_depth;
		}
		// A forced correction is aimed before its first tick runs, so `at` can still lie ahead.
		bool contains(std::uint32_t tick) const noexcept
		{
			return tick >= first() && tick < m_at;
		}
		bool all_known() const noexcept
		{
			return m_all_known;
		}

	private:
		enum class state : std::uint8_t
		{
			ready,
			running,
			closing,
			done,
		};

		std::uint32_t m_at = 0, m_depth = 0;
		bool m_all_known = false;
		state m_state = state::ready;
	};

	// The tick that the game runs a second time, while it does: each tick of a correction's window in turn, the tick that a
	// takeover goes back into, or the one a test repeats. The boundary that starts such a tick has run already, so the
	// session enters it at the input that follows.
	class repeated_tick
	{
	public:
		void begin(std::uint32_t tick) noexcept
		{
			m_index = tick;
			m_active = true;
		}
		// The tick is done, and so is the boundary after it: that tick runs again too.
		void advance() noexcept
		{
			++m_index;
		}
		void end() noexcept
		{
			m_active = false;
		}

		bool active() const noexcept
		{
			return m_active;
		}
		// The last one that ran again, once none does.
		std::uint32_t index() const noexcept
		{
			return m_index;
		}

	private:
		std::uint32_t m_index = 0;
		bool m_active = false;
	};
} // namespace pbd::rollback
