#pragma once

#include <atomic>
#include <optional>
#include <type_traits>

namespace pbd
{
	// Requested only by diagnostics. One owner publishes; any reader must acquire the
	// completed value before copying it. A stopped publisher never makes readers wait.
	template <typename T>
	class requested_snapshot
	{
		enum : unsigned
		{
			empty,
			requested,
			writing,
			ready,
			reading
		};
		std::atomic<unsigned> phase{empty};
		T value{};

	public:
		static_assert(std::is_trivially_copyable_v<T>);
		static_assert(std::atomic<unsigned>::is_always_lock_free);
		bool request() noexcept
		{
			unsigned expected = empty;
			return phase.compare_exchange_strong(expected, requested, std::memory_order_acq_rel);
		}
		template <typename Capture>
		void publish(Capture capture) noexcept
		{
			unsigned expected = requested;
			if (!phase.compare_exchange_strong(expected, writing, std::memory_order_acq_rel))
				return;
			try
			{
				value = capture();
			}
			catch (...)
			{
				phase.store(requested, std::memory_order_release);
				return;
			}
			phase.store(ready, std::memory_order_release);
		}
		std::optional<T> take() noexcept
		{
			unsigned expected = ready;
			if (!phase.compare_exchange_strong(expected, reading, std::memory_order_acquire))
				return {};
			const T copy = value;
			phase.store(empty, std::memory_order_release);
			return copy;
		}
	};
} // namespace pbd
