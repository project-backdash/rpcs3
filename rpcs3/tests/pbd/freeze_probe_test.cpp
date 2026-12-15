#include "Emu/PBD/core/session/pbd_diagnostic_slot.h"
#include "Emu/PBD/core/session/pbd_freeze_probe.h"
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <thread>

struct fact
{
	unsigned long long sequence = 0, pc = 0, lr = 0, object = 0;
};
int main()
{
	// The ordinary player environment does not opt into measurement.
#ifdef _WIN32
	_putenv_s("PBD_TEST_MEASUREMENT", "");
#else
	unsetenv("PBD_TEST_MEASUREMENT");
#endif
	using pbd::freeze_probe::due;
	assert(!due(false, false, 1, 4'000'000'001ull));
	assert(due(false, false, 1, 4'000'000'002ull));
	assert(!due(true, false, 1, 9'000'000'000ull));
	assert(!due(false, true, 1, 9'000'000'000ull));
	assert(!due(false, false, 10, 9));
	unsigned collections = 0;
	bool dumped = false;
	for (unsigned long long now = 1; now <= 4'000'000'001ull; now += 1'000'000)
		if (due(dumped, false, 1, now))
		{
			++collections;
			dumped = true;
		}
	assert(collections == 0);
	for (unsigned i = 0; i < 10; ++i)
		if (due(dumped, false, 1, 4'000'000'002ull + i))
		{
			++collections;
			dumped = true;
		}
	assert(collections == 1);

	// A held game records each stall once. The same quiet stretch is not recorded again; a later boundary or the end of
	// a hold starts the next stall.
	pbd::freeze_probe::stall_records stalls;
	assert(!stalls.take(false, 1, 4'000'000'001ull));
	assert(stalls.take(false, 1, 4'000'000'002ull));
	assert(!stalls.take(false, 1, 9'000'000'000ull));
	assert(!stalls.take(true, 20'000'000'000ull, 30'000'000'000ull));
	assert(stalls.take(false, 20'000'000'000ull, 24'000'000'001ull));
	assert(!stalls.take(false, 20'000'000'000ull, 25'000'000'000ull));
	unsigned records = 0;
	for (unsigned long long stall = 1; stall <= 12; ++stall)
	{
		const unsigned long long quiet_from = 100'000'000'000ull * stall;
		for (unsigned long long elapsed = 0; elapsed <= 6'000'000'000ull; elapsed += 10'000'000)
			records += stalls.take(false, quiet_from, quiet_from + elapsed) ? 1 : 0;
	}
	assert(records == 12);

	pbd::diagnostic_slot<fact> slot;
	assert(slot.read().sequence == 0);
	slot.publish({1, 2, 3, 4});
	assert(slot.read().pc == 2);
	assert(slot.read().lr == 3);
	std::atomic<bool> finished{false};
	std::thread writer([&]
		{
			for (unsigned long long i = 2; i <= 100000; ++i)
				slot.publish({i, i * 2, i * 3, i * 4});
			finished.store(true, std::memory_order_release);
		});
	unsigned long long previous = 1;
	do
	{
		const auto row = slot.read();
		assert(row.sequence >= previous);
		assert(row.pc == row.sequence * 2 && row.lr == row.sequence * 3 && row.object == row.sequence * 4);
		previous = row.sequence;
	} while (!finished.load(std::memory_order_acquire));
	writer.join();
	assert(slot.read().sequence == 100000);
	std::cout << "PASS trigger measurement-off, held, threshold, one-shot, one record per stall, zero cold callbacks before trigger; slot default, retention, 100000 coherent publications\n";
}
