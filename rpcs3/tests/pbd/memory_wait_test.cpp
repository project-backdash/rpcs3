#include "pbd_test.h"
#include "test_ppu.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/System.h"

#include <atomic>
#include <chrono>
#include <thread>

using pbd::test::check;

namespace
{
	std::unique_ptr<ppu_thread> make_ppu()
	{
		Emu.SetTestMode();
		return pbd::test::make_ppu("memory-wait-test");
	}
} // namespace

PBD_TEST(PbdMemoryWait, EveryEndOfAWaitGivesTheShareBack)
{
	const auto ppu = make_ppu();
	const pbd::test::running_ppu guest{*ppu};
	check(guest.has_share());
	{
		const pbd::memory_wait away{*ppu};
		check(!vm::g_tls_locked && ppu->state & cpu_flag::wait);
	}
	check(guest.has_share());
	try
	{
		const pbd::memory_wait away{*ppu};
		throw 1;
	}
	catch (int)
	{
		check(guest.has_share(), "an exception left the wait without the share");
	}
	{
		const pbd::memory_wait away{*ppu};
		ppu->state += cpu_flag::req_exit;
	}
	check(guest.has_share(), "a stop left the wait without the share");
	check(ppu->state & cpu_flag::exit, "the wait took the stop away");
}

PBD_TEST(PbdMemoryWait, WhatTheSchedulerAskedForWaitsForTheGuest)
{
	const auto ppu = make_ppu();
	const pbd::test::running_ppu guest{*ppu};
	{
		const pbd::memory_wait away{*ppu};
		ppu->state += cpu_flag::suspend + cpu_flag::signal;
	}
	check(guest.has_share());
	check(ppu->state.all_of(cpu_flag::suspend + cpu_flag::signal));
}

PBD_TEST(PbdMemoryWait, AShareThatTheCallerLetGoStaysAway)
{
	const auto ppu = make_ppu();
	const pbd::test::running_ppu guest{*ppu};
	vm::temporary_unlock(*ppu);
	pbd::yield_unlocked(*ppu);
	check(!vm::g_tls_locked && ppu->state & cpu_flag::wait);
}

PBD_TEST(PbdMemoryWait, AShareLetGoByHandCanBeTakenBack)
{
	const auto ppu = make_ppu();
	const pbd::test::running_ppu guest{*ppu};
	vm::temporary_unlock(*ppu);
	pbd::take_memory_share(*ppu);
	check(guest.has_share());
}

PBD_TEST(PbdMemoryWait, AStoreOfAnotherThreadIsOverWhenTheWaitEnds)
{
	const auto ppu = make_ppu();
	std::atomic<bool> storing{false}, ending{false}, stored{false}, returned{false};
	std::jthread other;
	const pbd::test::running_ppu guest{*ppu};
	{
		const pbd::memory_wait away{*ppu};
		other = std::jthread([&]
			{
				const auto range = vm::alloc_range_lock();
				{
					const vm::writer_lock store(0x10080000, range);
					storing = true;
					storing.notify_one();
					ending.wait(false);
					// The wait's end takes this flag away as it asks for the share: before that the store is not let go.
					while (ppu->state & cpu_flag::notify && !returned)
						std::this_thread::yield();
					// A wait that asks and does not wait gets a moment to return.
					std::this_thread::sleep_for(std::chrono::milliseconds(20));
					stored = true;
				}
				vm::free_range_lock(range);
			});
		storing.wait(false);
		ppu->state += cpu_flag::notify;
		ending = true;
		ending.notify_one();
	}
	const bool over = stored.load();
	returned = true;
	check(over, "the wait ended inside the store of another thread");
	check(guest.has_share());
}
