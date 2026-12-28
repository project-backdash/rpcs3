#pragma once

#include "util/types.hpp"

#include <algorithm>
#include <array>
#include <atomic>

// Early present's steady rhythm: frames go out on a grid at the game's vblank period that follows the frames, so uneven
// frame times reach the screen evenly; a frame is never held past the next vblank.
namespace pbd::present_pacing
{
	// The last scheduled guest vblank and the scheduled period (get_system_time, microseconds); catch-up vblanks are not
	// part of the rhythm.
	inline std::atomic<u64> vblank_us{0};
	inline std::atomic<u32> period_us{16'667};
	// Set when early flush hands a live frame to the renderer: the vblank it ran after and when its flip was written.
	inline std::atomic<u64> frame_vblank_us{0};
	inline std::atomic<u64> frame_written_us{0};

	/** Recent values of one measurement, for percentiles. */
	template <u32 Size>
	class sample_window
	{
	public:
		void add(s32 value)
		{
			m_values[m_next] = value;
			m_next = (m_next + 1) % Size;
			m_count = std::min(m_count + 1, Size);
		}
		void shift(s32 by)
		{
			for (u32 i = 0; i < m_count; ++i)
				m_values[i] -= by;
		}
		s32 percentile(u32 percent) const
		{
			if (!m_count)
				return 0;
			std::array<s32, Size> sorted{};
			std::copy_n(m_values.begin(), m_count, sorted.begin());
			const u32 at = std::min(m_count - 1, (m_count * percent) / 100);
			std::nth_element(sorted.begin(), sorted.begin() + at, sorted.begin() + m_count);
			return sorted[at];
		}
		u32 count() const
		{
			return m_count;
		}
		u32 within(s32 low, s32 high) const
		{
			return static_cast<u32>(std::count_if(m_values.begin(), m_values.begin() + m_count, [&](s32 value)
				{
					return value >= low && value <= high;
				}));
		}
		void clear()
		{
			m_next = m_count = 0;
		}

	private:
		std::array<s32, Size> m_values{};
		u32 m_next = 0, m_count = 0;
	};

	class cadence
	{
	public:
		static constexpr u32 window = 120; // two seconds of frames
		static constexpr s32 margin_us = 1'000;
		static constexpr s32 decay_us = 50; // the grid comes earlier by at most this much per frame

		/**
		 * When to show a frame ready at `ready`: its slot on the grid, at once when it missed the slot, and never after
		 * `latest`. `period` is the game's vblank period.
		 */
		u64 target(u64 ready, u64 latest, u32 period);

	private:
		sample_window<window> m_offsets;
		u64 m_slot = 0;
	};

	/** What the renderer reports about the rhythm: where the time went and how evenly frames left. */
	struct stats
	{
		u64 paced = 0, late = 0, held_us = 0, last_shown_us = 0;
		sample_window<600> after_vblank, to_renderer, intervals;
	};

	/**
	 * Called by the renderer just before it shows a guest flip: holds a frame that early flush handed over until its
	 * slot. A frame whose vblank has already been followed by another goes at once: the game already waits for its flip.
	 */
	void hold(cadence& rhythm, stats& counts);
} // namespace pbd::present_pacing
