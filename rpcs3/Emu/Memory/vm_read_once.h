#pragma once

#include <array>
#include <bit>
#include <cstdint>

namespace vm
{
	enum class read_result
	{
		ok,
		unreadable,
		lock_busy
	};

	// Use the existing range-reader protocol, but decline any active memory writer. The last slot belongs
	// to the global writer. A single CAS reserves a reader slot; contention or exhaustion never waits.
	template <typename Bits, typename Ranges, typename Readable, typename Copy>
	read_result read_once(Bits& bits, Ranges& ranges, std::uint32_t begin, std::uint32_t size,
		Readable readable, Copy copy)
	{
		const std::uint64_t used = bits.load();
		const auto slot = static_cast<unsigned>(std::countr_one(used));
		if (slot >= 63 || !bits.compare_and_swap_test(used, used | (used + 1)))
			return read_result::lock_busy;
		struct release_slot
		{
			Bits& bits;
			Ranges& ranges;
			unsigned slot;
			~release_slot()
			{
				ranges[slot].release(0);
				bits.fetch_and(~(std::uint64_t{1} << slot));
			}
		} release{bits, ranges, slot};
		ranges[slot].store(begin | (std::uint64_t{size} << 32));
		if (ranges[63].load())
			return read_result::lock_busy;
		if (!readable())
			return read_result::unreadable;
		// Mapping changes can start during the page check. A later writer observes our published range
		// and cannot unmap it until the copy releases the slot, just as in try_access_locked.
		if (ranges[63].load())
			return read_result::lock_busy;
		copy();
		return read_result::ok;
	}
} // namespace vm
