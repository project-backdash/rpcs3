#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_freeze_lock.h"
#include "Emu/Memory/vm_read_once.h"

#include <array>
#include <atomic>
#include <cstdint>

using pbd::test::check;

namespace
{
	// The interface vm::read_once uses of the reservation bits and range slots.
	struct atomic_word
	{
		std::atomic<std::uint64_t> value{0};
		auto load() const
		{
			return value.load();
		}
		void store(std::uint64_t v)
		{
			value.store(v);
		}
		void release(std::uint64_t v)
		{
			value.store(v);
		}
		bool compare_and_swap_test(std::uint64_t old, std::uint64_t v)
		{
			return value.compare_exchange_strong(old, v);
		}
		void fetch_and(std::uint64_t v)
		{
			value.fetch_and(v);
		}
	};
} // namespace

PBD_TEST(PbdFreezeLock, ReadersTryOnceAndReleaseOnlyAnAcquiredLock)
{
	// A blocking acquisition would deadlock the probe if the frozen thread owned this lock. Count the
	// calls instead, so even a regression to a blocking lock is observable without a scheduler deadline.
	struct observed_mutex
	{
		bool held = true;
		unsigned attempts = 0, blocking = 0, releases = 0;

		bool try_lock_shared()
		{
			++attempts;
			return !held;
		}
		void lock_shared()
		{
			++blocking;
		}
		void unlock_shared()
		{
			++releases;
		}
	} registry, object;

	for (auto* lock : {&registry, &object})
	{
		check(!pbd::freeze_probe::try_reader(*lock));
		check(lock->attempts == 1 && !lock->blocking && !lock->releases);
		lock->held = false;
		{
			const auto reader = pbd::freeze_probe::try_reader(*lock);
			check(reader && lock->attempts == 2 && !lock->blocking && !lock->releases);
		}
		check(lock->releases == 1);
	}
}

PBD_TEST(PbdFreezeLock, MemoryReadDeclinesAnActiveWriter)
{
	atomic_word bits;
	std::array<atomic_word, 64> ranges;
	unsigned copies = 0;
	auto read = [&](auto readable)
	{
		return vm::read_once(bits, ranges, 0x1000, 8, readable, [&]
			{
				++copies;
			});
	};
	ranges[63].store(0x8000000000001000ull);
	check(read([]
			  {
				  return true;
			  }) == vm::read_result::lock_busy);
	check(bits.load() == 0 && ranges[0].load() == 0 && copies == 0);
	ranges[63].store(0);
	bits.store(0x7fffffffffffffffull);
	check(read([]
			  {
				  return true;
			  }) == vm::read_result::lock_busy);
	check(bits.load() == 0x7fffffffffffffffull && copies == 0);
	bits.store(0);
	check(read([]
			  {
				  return false;
			  }) == vm::read_result::unreadable);
	check(bits.load() == 0 && ranges[0].load() == 0);
	check(read([&]
			  {
				  ranges[63].store(1);
				  return true;
			  }) == vm::read_result::lock_busy);
	check(bits.load() == 0 && copies == 0);
	ranges[63].store(0);
	check(read([]
			  {
				  return true;
			  }) == vm::read_result::ok);
	check(copies == 1 && bits.load() == 0 && ranges[0].load() == 0);
}
