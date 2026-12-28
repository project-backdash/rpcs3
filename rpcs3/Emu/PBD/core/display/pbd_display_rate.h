#pragma once

#include "Emu/PBD/core/session/pbd_supported_title.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>

namespace pbd::display_rate
{
	struct sample
	{
		double hz = 0.;
		std::string source = "unavailable";
	};

	// The rate of the game's monitor as last read; 60 Hz until a read succeeds. One thread stores it and others read it, and a
	// move to another monitor cannot mix two readings: the rate and its source change together.
	class latest
	{
		mutable std::mutex m_mutex;
		sample m_sample;

	public:
		explicit latest(std::string unread) : m_sample{60., std::move(unread)} {}
		void store(sample value)
		{
			std::lock_guard lock(m_mutex);
			m_sample = std::move(value);
		}
		sample read() const
		{
			std::lock_guard lock(m_mutex);
			return m_sample;
		}
	};

	inline double frame_limit(double refresh_hz)
	{
		// The supported title runs at 60 Hz, and a slower display must not hold its flips across guest vblanks. Every other game
		// is limited to the display's rate, as in upstream.
		return supported_title::running() ? std::max(60., refresh_hz) : refresh_hz;
	}
} // namespace pbd::display_rate
