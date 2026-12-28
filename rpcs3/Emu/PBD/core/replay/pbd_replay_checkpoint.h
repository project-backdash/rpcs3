#pragma once

// Replay page images are compressed by one host worker, at most two in flight. Jobs own their bytes, so deleting a
// checkpoint never leaves a worker on session or guest memory.

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace pbd::replay_checkpoint
{
	struct block
	{
		std::vector<std::uint8_t> bytes;
		std::size_t raw_size = 0;
		bool packed = false;

		void compress() noexcept;
		bool expand(std::vector<std::uint8_t>& out) const noexcept;
	};
	struct image
	{
		block pages, journal;
		std::atomic<bool> ready{false};
		void wait() const noexcept
		{
			while (!ready.load(std::memory_order_acquire))
				ready.wait(false, std::memory_order_acquire);
		}
		std::size_t bytes() const noexcept
		{
			return pages.bytes.capacity() + journal.bytes.capacity();
		}
	};
	class compressor
	{
		std::mutex m_mutex;
		std::condition_variable m_wake;
		std::deque<std::shared_ptr<image>> m_queue;
		std::size_t m_pending = 0;
		bool m_stopping = false;
		std::thread m_worker;

		void run() noexcept;

	public:
		static constexpr std::size_t capacity = 2;
		compressor();
		~compressor();
		compressor(const compressor&) = delete;
		compressor& operator=(const compressor&) = delete;

		// A full queue leaves both source buffers intact. The owner may retry at the next checkpoint without waiting.
		std::shared_ptr<image> submit(std::vector<std::uint8_t>& pages, std::vector<std::uint8_t>& journal) noexcept;
	};
} // namespace pbd::replay_checkpoint
