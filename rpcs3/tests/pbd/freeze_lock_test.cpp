#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_freeze_lock.h"
#include "Emu/Memory/vm_read_once.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>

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

PBD_TEST(PbdFreezeLock, HeldRegistryAndObjectLocksLeaveTheCaptureGoing)
{
	std::shared_mutex registry, object;
	std::promise<void> held, release;
	auto released = release.get_future();
	std::thread owner([&]
		{
			std::unique_lock table(registry), queue(object);
			held.set_value();
			released.wait();
		});
	held.get_future().wait();
	// Keep the owner locked until a complete diagnostic has returned, not just until a timeout expires.
	auto capture = std::async(std::launch::async, [&]
		{
			std::string text;
			if (!pbd::freeze_probe::try_reader(registry))
				text += pbd::freeze_probe::lock_busy;
			if (!pbd::freeze_probe::try_reader(object))
				text += pbd::freeze_probe::lock_busy;
			return text + "graphics reached\n";
		});
	const bool returned_while_held = capture.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
	const auto text = returned_while_held ? capture.get() : std::string();
	release.set_value();
	owner.join();

	check(returned_while_held, "the capture waited for a held lock");
	check(text == "unavailable: lock busy\nunavailable: lock busy\ngraphics reached\n");
	check(pbd::freeze_probe::try_reader(registry));
	check(pbd::freeze_probe::try_reader(object));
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
