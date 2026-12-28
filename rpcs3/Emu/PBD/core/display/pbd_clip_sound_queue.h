#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace pbd::clips
{
	struct sound_block
	{
		std::uint64_t timestamp_us = 0;
		std::uint32_t samples = 0; // for each channel
		std::uint16_t channels = 0;
		std::vector<std::uint8_t> bytes; // interleaved 32-bit floats
		std::uint32_t lost = 0;          // samples of the game's sound missing right before this block
	};

	// The game's sound on its way to the encoder thread. The audio thread never waits: a block it cannot hand over because
	// the lock is taken goes along with the next one. Blocks are dropped only when the encoder is far behind, and the next
	// block then says how much is missing, so that it still lands where it was heard.
	class sound_queue
	{
		static constexpr std::size_t limit = 32;
		std::deque<sound_block> m_held; // the audio thread's own
		std::uint32_t m_lost = 0;       // the audio thread's own
		std::deque<sound_block> m_ready;

	public:
		// For the audio thread; `mutex` guards ready() and take(). False when the block was dropped.
		template <class Mutex>
		bool offer(sound_block block, Mutex& mutex)
		{
			const bool room = m_held.size() < limit;
			if (room)
			{
				block.lost = std::exchange(m_lost, 0);
				m_held.push_back(std::move(block));
			}
			else
				m_lost += block.samples;
			if (const std::unique_lock lock(mutex, std::try_to_lock); lock)
			{
				for (; !m_held.empty() && m_ready.size() < limit; m_held.pop_front())
					m_ready.push_back(std::move(m_held.front()));
			}
			return room;
		}
		// For the audio thread, when nobody records: what it still holds belongs to the past.
		void forget()
		{
			m_held.clear();
			m_lost = 0;
		}
		// For the encoder thread, with the lock held.
		bool ready() const
		{
			return !m_ready.empty();
		}
		std::deque<sound_block> take()
		{
			return std::exchange(m_ready, {});
		}
	};
} // namespace pbd::clips
