#pragma once

#include "util/types.hpp"

// The battle clock (PBD_BATTLE_CLOCK, always on under direct-v1): the time that the game's main thread reads follows the
// battle, not the host. A tick reads the anchor plus one sixtieth of a second for each tick before it, fixed when it
// starts, so a tick that runs again reads what it read the first time. See docs/design/netcode-restore-clock.md.

namespace pbd::session_runtime
{
	class battle_clock_state
	{
	public:
		// Version 2 also lets a frame that has read its start time go on to the next tick's time.
		void enable(u32 version, u64 frequency) noexcept;
		bool enabled() const noexcept
		{
			return m_version != 0;
		}
		// 0 when off.
		u32 version() const noexcept
		{
			return m_version;
		}

		// The session configures during module loading, before Emulator::FixGuestTime restores the savestate's timebase, so
		// the anchor is taken on first use. False while there is none.
		bool take_anchor() noexcept;
		// A fresh boot restores no timebase: the game's time starts from this one, and what it read before is accepted.
		void start_at(u64 timebase) noexcept;
		bool running() const noexcept
		{
			return enabled() && m_anchored;
		}
		u64 anchor() const noexcept
		{
			return m_anchor;
		}
		bool read_before_anchor() const noexcept
		{
			return m_read_before_anchor;
		}

		// The game's code around the frame-start sample is compared once, before version 2 relies on it.
		bool needs_code_check() const noexcept
		{
			return m_version == 2 && !m_code_checked;
		}
		void code_checked() noexcept
		{
			m_code_checked = true;
		}

		// Tick `index` runs from here, for the first time or again.
		void begin_tick(u32 index) noexcept;
		// The next tick to run is `to` instead of `from`, and the game's time goes on by one tick all the same.
		void renumber(u32 from, u32 to) noexcept;

		// The guest time that tick `index` runs at. It needs the anchor.
		u64 time_at(u64 index) const noexcept
		{
			return m_anchor + (index + 1) * m_frequency / 60;
		}
		// What a read of the timebase gives. `at_frame_start` is the read that stamps a frame's start.
		u64 read(u64 live, bool at_frame_start) noexcept;
		// Gives tick `index` its frame-start time. The page is not saved for undo first: a correction writes this word after
		// its restore, and again before each tick it runs.
		bool write_frame_start(u64 index) noexcept;
		// Whether the running tick was given its frame-start time.
		bool frame_start_written() const noexcept
		{
			return m_frame_start_written;
		}

		u64 reads() const noexcept
		{
			return m_reads;
		}
		u64 frame_samples() const noexcept
		{
			return m_frame_samples;
		}

	private:
		u32 m_version = 0;
		u64 m_frequency = 0, m_anchor = 0;
		s64 m_tick = -1;
		bool m_anchored = false, m_read_before_anchor = false, m_code_checked = false;
		// Whether this frame has read its start time. It is cleared at every boundary, so no checkpoint holds it.
		bool m_frame_started = false;
		bool m_frame_start_written = false;
		u64 m_reads = 0, m_frame_samples = 0;
	};
} // namespace pbd::session_runtime
