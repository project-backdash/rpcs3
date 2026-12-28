#pragma once

#include <cstdint>
#include <utility>

// When to rebuild a swapchain the driver reports suboptimal. Reports for an unchanged window are followed a bounded
// number of times, so a driver that calls every swapchain suboptimal does not force a rebuild per flip.
namespace pbd::swapchain_rebuild
{
	constexpr std::uint32_t same_window_limit = 2;
	// About a second of frames whose acquire and present both succeeded.
	constexpr std::uint32_t clean_frames_to_follow_again = 60;

	class rule
	{
		std::uint32_t m_same_window = 0; // rebuilds asked for by a suboptimal report for an unchanged window, since the last reset
		std::uint32_t m_clean = 0;       // frames in a row whose acquire and present both succeeded
		bool m_frame_clean = true;       // no suboptimal report yet for the frame being shown
		bool m_held_reported = false;

		void reset() noexcept
		{
			m_same_window = 0;
			m_clean = 0;
			m_frame_clean = true;
			m_held_reported = false;
		}

	public:
		// A rebuild starts. `suboptimal_only`: the only reason is a suboptimal report (nothing out of date or unavailable);
		// `same_window`: the window still has the size and monitor the replaced swapchain was made for.
		void rebuilding(bool suboptimal_only, bool same_window) noexcept
		{
			if (suboptimal_only && same_window)
			{
				++m_same_window;
				m_frame_clean = true;
			}
			else
				reset();
		}

		// A suboptimal report from the acquire or the present of the frame being shown. Returns whether it rebuilds the
		// swapchain; a report for a changed window is always followed by the caller.
		bool suboptimal() noexcept
		{
			m_clean = 0;
			m_frame_clean = false;
			return m_same_window < same_window_limit;
		}

		// The frame being shown was presented; `success`: the present returned success. A frame counts as clean only when its
		// acquire made no suboptimal report either, and after a run of clean frames a later report is followed again.
		void presented(bool success) noexcept
		{
			if (!success || !m_frame_clean)
				m_clean = 0;
			else if (m_clean < clean_frames_to_follow_again && ++m_clean == clean_frames_to_follow_again)
			{
				m_same_window = 0;
				m_held_reported = false;
			}
			m_frame_clean = true;
		}

		// True the first time a report is not followed since the last reset, for the one warning that says so.
		bool report_held() noexcept
		{
			return !std::exchange(m_held_reported, true);
		}

		std::uint32_t same_window_rebuilds() const noexcept
		{
			return m_same_window;
		}
	};

	// Whether the `count`th of a repeated event is logged (a result other than success, a swapchain made): the first eight,
	// then every hundredth, so an event the driver repeats on every frame stays visible without filling the log.
	constexpr bool log_status(std::uint64_t count) noexcept
	{
		return count != 0 && (count <= 8 || count % 100 == 0);
	}

	// Makes a swapchain to replace `old`, retiring it either way. A refused full-screen exclusive request is retried
	// once without it, with the retired swapchain destroyed first. Returns whether a swapchain was made.
	template <typename Handle, typename Create, typename Destroy>
	bool create_replacing(Handle old, bool exclusive, Create&& create, Destroy&& destroy)
	{
		bool made = create(exclusive, old);
		if (!made && exclusive)
		{
			if (old)
				destroy(std::exchange(old, Handle{}));
			made = create(false, Handle{});
		}
		if (old)
			destroy(old);
		return made;
	}

	// Retries a refused swapchain rebuild until rendering can go on, `stopped` says to give up, or all `attempts` fail.
	template <typename Attempt, typename Stopped, typename Wait>
	bool rebuild_with_retries(std::uint32_t attempts, Attempt&& attempt, Stopped&& stopped, Wait&& wait)
	{
		for (std::uint32_t i = 0; i < attempts; ++i)
		{
			if (attempt())
				return true;
			if (stopped())
				return false;
			wait();
		}
		return false;
	}
} // namespace pbd::swapchain_rebuild
