#pragma once

#include <cstdint>

// Black-frame probe (PBD_BLACK_PROBE): which presented frames are sampled for being black. It only records, and only in a
// diagnostic build; a player build tags no frame.
namespace pbd::black_probe
{
	enum class kind : std::uint32_t
	{
		none,
		post_window, // the first four live frames after a restore's last withheld frame
		in_flight,   // submitted before a restore that the renderer ends after it, while the window runs
		baseline     // every 60th other live frame
	};

	struct tag
	{
		kind why = kind::none;
		std::uint32_t marker = 0; // the window's restore marker (its slot + 1)
		// post_window: the frame's place after the window, from 1. in_flight: frames ended since the restore + 1, and in the
		// second byte its place when it is a post_window frame too.
		std::uint32_t index = 0;
	};

	// Tags each live frame as its flip is queued. RSX thread only.
	class tagger
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		std::uint32_t m_marker = 0; // the last window's marker
		std::uint32_t m_after = 0;  // the place of the next live frame after that window; 0 = none pending
		std::uint32_t m_live = 0;   // other live frames

	public:
		// The renderer reached the marker of a restore; the frames from here on are withheld.
		void window_began(std::uint32_t marker) noexcept
		{
			m_marker = marker;
		}
		// Its last withheld frame ended.
		void window_ended() noexcept
		{
			m_after = 1;
		}
		// `restore_ahead`: a restore's marker is still ahead of the renderer, `age` frame ends after it was set.
		tag live_frame(bool restore_ahead, std::uint32_t next_marker, std::uint32_t age) noexcept
		{
			const std::uint32_t post = m_after;
			if (m_after)
				m_after = m_after >= 4 ? 0 : m_after + 1;
			if (restore_ahead)
				return {kind::in_flight, next_marker, (age + 1) | (post << 8)};
			if (post)
				return {kind::post_window, m_marker, post};
			if (++m_live % 60 == 0)
				return {kind::baseline, m_marker, 0};
			return {};
		}
#else
	public:
		void window_began(std::uint32_t) noexcept
		{
		}
		void window_ended() noexcept
		{
		}
		tag live_frame(bool, std::uint32_t, std::uint32_t) noexcept
		{
			return {};
		}
#endif
	};
} // namespace pbd::black_probe
