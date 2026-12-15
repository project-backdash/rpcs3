#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace pbd::foreign_writes
{
	struct writer
	{
		std::uint64_t thread_id = 0;
		std::uint32_t page = 0;
		bool guest = true;
	};

	struct snapshot
	{
		std::uint64_t count = 0;
		std::uint32_t writers = 0;
		std::array<writer, 4> first{};
	};

	// start, record and finish share the existing fault-capture lock. Only total is read outside it, by the freeze writer.
	class counter
	{
		static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
		std::atomic<std::uint64_t> count{0};
		snapshot saved{};
		bool active = false;

	public:
		void start() noexcept
		{
			saved = {};
			count.store(0, std::memory_order_relaxed);
			active = true;
		}

		void record(std::uint64_t thread_id, std::uint32_t page, bool guest = true) noexcept
		{
			if (!active)
				return;
			++saved.count;
			count.store(saved.count, std::memory_order_relaxed);
			if (saved.writers == saved.first.size())
				return;
			for (std::uint32_t i = 0; i < saved.writers; ++i)
				if (saved.first[i].thread_id == thread_id && saved.first[i].guest == guest)
					return;
			saved.first[saved.writers++] = {thread_id, page, guest};
		}

		snapshot finish() noexcept
		{
			active = false;
			return saved;
		}

		std::uint64_t total() const noexcept
		{
			return count.load(std::memory_order_relaxed);
		}
	};
} // namespace pbd::foreign_writes
