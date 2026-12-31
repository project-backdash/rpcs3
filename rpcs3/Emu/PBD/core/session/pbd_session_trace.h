#pragma once

#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace pbd::session_trace
{
	enum class write_failure
	{
		disable,
		drop_row
	};

	// The owner publishes copies of confirmed rows. Slow or failed diagnostic storage never owns game history.
	template <typename Row, std::size_t Capacity = 4096>
	class buffer
	{
		// Without an initializer: with one, MSVC works out thousands of default rows in every file that includes this and
		// takes gigabytes for it. A row is always written before it is read.
		std::array<Row, Capacity> rows;
		std::atomic<std::uint64_t> read{0}, written{0}, lost{0};
		std::atomic<bool> failed{false};

	public:
		template <typename Capture>
		bool push(Capture capture) noexcept
		{
			const auto next = written.load(std::memory_order_relaxed);
			if (failed.load(std::memory_order_acquire) || next - read.load(std::memory_order_acquire) == Capacity ||
				!pbd::try_optional([&]
					{
						rows[next % Capacity] = capture();
					}))
			{
				lost.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			written.store(next + 1, std::memory_order_release);
			return true;
		}
		template <typename Write>
		void consume(Write write, write_failure failure = write_failure::disable)
		{
			for (std::size_t count = 0; count < Capacity && !disabled(); ++count)
			{
				const auto next = read.load(std::memory_order_relaxed);
				if (next == written.load(std::memory_order_acquire))
					return;
				// A summary owns its text. Transfer that storage before freeing the slot instead of allocating another copy.
				const Row row = std::move(rows[next % Capacity]);
				read.store(next + 1, std::memory_order_release);
				bool stored = false;
				if (!pbd::try_optional([&]
						{
							stored = write(row);
						}) ||
					!stored)
				{
					// Independent summaries can lose a row without invalidating the ones that follow it.
					if (failure == write_failure::drop_row)
					{
						lost.fetch_add(1, std::memory_order_relaxed);
						continue;
					}
					failed.store(true, std::memory_order_release);
					return;
				}
			}
		}
		bool disabled() const noexcept
		{
			return failed.load(std::memory_order_acquire);
		}
		std::uint64_t dropped() const noexcept
		{
			return lost.load(std::memory_order_relaxed);
		}
	};
} // namespace pbd::session_trace
