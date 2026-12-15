#include "Emu/PBD/core/session/pbd_freeze_lock.h"
#include "Emu/Memory/vm_read_once.h"
#include <atomic>
#include <cassert>
#include <future>
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <thread>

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

int main()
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
	assert(capture.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready);
	assert(capture.get() == "unavailable: lock busy\nunavailable: lock busy\ngraphics reached\n");
	release.set_value();
	owner.join();
	assert(pbd::freeze_probe::try_reader(registry));
	assert(pbd::freeze_probe::try_reader(object));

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
	assert(read([]
			   {
				   return true;
			   }) == vm::read_result::lock_busy);
	assert(bits.load() == 0 && ranges[0].load() == 0 && copies == 0);
	ranges[63].store(0);
	bits.store(0x7fffffffffffffffull);
	assert(read([]
			   {
				   return true;
			   }) == vm::read_result::lock_busy);
	assert(bits.load() == 0x7fffffffffffffffull && copies == 0);
	bits.store(0);
	assert(read([]
			   {
				   return false;
			   }) == vm::read_result::unreadable);
	assert(bits.load() == 0 && ranges[0].load() == 0);
	assert(read([&]
			   {
				   ranges[63].store(1);
				   return true;
			   }) == vm::read_result::lock_busy);
	assert(bits.load() == 0 && copies == 0);
	ranges[63].store(0);
	assert(read([]
			   {
				   return true;
			   }) == vm::read_result::ok);
	assert(copies == 1 && bits.load() == 0 && ranges[0].load() == 0);
	std::cout << "held registry/object and memory-range locks return unavailable; capture continues\n";
}
