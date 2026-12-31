#pragma once

#include <array>
#include <atomic>
#include <type_traits>

namespace pbd
{
	// One producer and one consumer exchange ownership of three slots. Neither accesses the other's slot;
	// release/acquire transfers the spare slot, so a stopped producer cannot strand a lock or a partial record.
	template <typename T>
	class diagnostic_slot
	{
		std::array<T, 3> slots{};
		std::atomic<unsigned> middle{1};
		unsigned back = 2, front = 0;

	public:
		static_assert(std::atomic<unsigned>::is_always_lock_free);
		static_assert(std::is_nothrow_copy_assignable_v<T> && std::is_nothrow_copy_constructible_v<T>);
		void publish(const T& value) noexcept
		{
			slots[back] = value;
			back = middle.exchange(back | 4, std::memory_order_acq_rel) & 3;
		}
		T read() noexcept
		{
			if (middle.load(std::memory_order_acquire) & 4)
				front = middle.exchange(front, std::memory_order_acq_rel) & 3;
			return slots[front];
		}
	};
} // namespace pbd
