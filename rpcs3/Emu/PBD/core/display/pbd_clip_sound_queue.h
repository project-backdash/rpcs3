#pragma once

#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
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

	// One sound producer and one encoder. Stop closes the same cursor that publishes a block,
	// so it can collect every accepted block without waiting for another callback.
	class sound_queue
	{
		static constexpr unsigned limit = 64;
		static constexpr unsigned closed = 1u << 31;
		std::array<sound_block, limit> blocks;
		std::atomic<unsigned> head{0}, tail{0};
		std::uint32_t lost = 0; // producer only

	public:
		template <class Copy>
		bool copy_samples(std::uint32_t samples, Copy copy) noexcept
		{
			bool accepted = false;
			if (!try_optional([&] { accepted = offer(copy()); }))
				lost += samples;
			return accepted;
		}

		bool offer(sound_block block)
		{
			auto end = tail.load();
			if (end & closed)
				return false;
			if (((end - head.load()) & ~closed) == limit)
			{
				lost += block.samples;
				return false;
			}
			block.lost = std::exchange(lost, 0);
			blocks[end % limit] = std::move(block);
			return tail.compare_exchange_strong(end, (end + 1) & ~closed);
		}
		void forget()
		{
			lost = 0;
		}
		bool ready() const
		{
			return head.load() != (tail.load() & ~closed);
		}
		std::deque<sound_block> take(bool accepting = true)
		{
			const auto end = (accepting ? tail.fetch_and(~closed) : tail.fetch_or(closed)) & ~closed;
			std::deque<sound_block> result;
			for (auto i = head.load(); i != end; i = (i + 1) & ~closed)
				result.push_back(std::move(blocks[i % limit]));
			head.store(end);
			return result;
		}
	};
} // namespace pbd::clips
