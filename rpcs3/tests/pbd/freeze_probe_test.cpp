#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_diagnostic_slot.h"
#include "Emu/PBD/core/session/pbd_freeze_probe.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>

using pbd::test::check;

namespace
{
	struct fact
	{
		unsigned long long sequence = 0, pc = 0, lr = 0, object = 0;
	};
} // namespace

PBD_TEST(PbdFreezeProbe, ProbeIsDueOnceAfterFourQuietSeconds)
{
	using pbd::freeze_probe::due;
	check(!due(false, false, 1, 4'000'000'001ull));
	check(due(false, false, 1, 4'000'000'002ull));
	check(!due(true, false, 1, 9'000'000'000ull));
	check(!due(false, true, 1, 9'000'000'000ull));
	check(!due(false, false, 10, 9));
	unsigned collections = 0;
	bool dumped = false;
	for (unsigned long long now = 1; now <= 4'000'000'001ull; now += 1'000'000)
		if (due(dumped, false, 1, now))
		{
			++collections;
			dumped = true;
		}
	check(collections == 0);
	for (unsigned i = 0; i < 10; ++i)
		if (due(dumped, false, 1, 4'000'000'002ull + i))
		{
			++collections;
			dumped = true;
		}
	check(collections == 1);
}

PBD_TEST(PbdFreezeProbe, HeldGameRecordsEachStallOnce)
{
	// The same quiet stretch is not recorded again; a later boundary or the end of a hold starts the next stall.
	pbd::freeze_probe::stall_records stalls;
	check(!stalls.take(false, 1, 4'000'000'001ull));
	check(stalls.take(false, 1, 4'000'000'002ull));
	check(!stalls.take(false, 1, 9'000'000'000ull));
	check(!stalls.take(true, 20'000'000'000ull, 30'000'000'000ull));
	check(stalls.take(false, 20'000'000'000ull, 24'000'000'001ull));
	check(!stalls.take(false, 20'000'000'000ull, 25'000'000'000ull));
	unsigned records = 0;
	for (unsigned long long stall = 1; stall <= 12; ++stall)
	{
		const unsigned long long quiet_from = 100'000'000'000ull * stall;
		for (unsigned long long elapsed = 0; elapsed <= 6'000'000'000ull; elapsed += 10'000'000)
			records += stalls.take(false, quiet_from, quiet_from + elapsed) ? 1u : 0u;
	}
	check(records == 12);
}

PBD_TEST(PbdFreezeProbe, SlotReadsOnlyWholePublications)
{
	pbd::diagnostic_slot<fact> slot;
	check(slot.read().sequence == 0);
	slot.publish({1, 2, 3, 4});
	check(slot.read().pc == 2);
	check(slot.read().lr == 3);
	{
		// The writer ends by itself, so a failed check below still joins it.
		std::atomic<bool> finished{false};
		std::jthread writer([&]
			{
				for (unsigned long long i = 2; i <= 100000; ++i)
					slot.publish({i, i * 2, i * 3, i * 4});
				finished.store(true, std::memory_order_release);
			});
		unsigned long long previous = 1;
		do
		{
			const auto row = slot.read();
			check(row.sequence >= previous);
			check(row.pc == row.sequence * 2 && row.lr == row.sequence * 3 && row.object == row.sequence * 4);
			previous = row.sequence;
		} while (!finished.load(std::memory_order_acquire));
	}
	check(slot.read().sequence == 100000);
}

PBD_TEST(PbdFreezeProbe, GeometryLinesShowTheBusyCountListsAndWorkerSemaphore)
{
	using namespace pbd::freeze_probe;
	const auto put = [](auto& image, std::size_t offset, std::uint32_t value)
	{
		for (unsigned byte = 0; byte < 4; ++byte)
			image[offset + byte] = static_cast<std::uint8_t>(value >> (24 - byte * 8));
	};
	// The stalled spin: busy 1 with nothing pending and the worker asleep on its semaphore.
	manager_image manager{};
	put(manager, 8, 1);
	put(manager, 0x14, 11423);
	put(manager, semaphore_offset, 0x96007900);
	list_image pending{}, requests{};
	put(pending, 0xc, 512);
	put(pending, 0x24, 0);
	put(requests, 0xc, 1);
	put(requests, 0x24, 511);
	const auto text = geometry_text(manager, pending, requests, semaphore_facts{.value = -1, .waiters = 1, .first_waiter = 0x01000005});
	const auto has = [&](std::string_view part)
	{
		return text.find(part) != std::string::npos;
	};
	check(has("geometry manager 10742880: busy 1 stopping 0 completed_frame 11423 semaphore 96007900 bytes 000000000000000000000001"),
		"the manager line lost its busy count, frame or semaphore id");
	check(has("geometry pending 107468e0: free_links 512 pending 0 bytes "), "the pending list counts are missing");
	check(has("geometry requests 10748114: free_links 1 free_requests 511 bytes "), "the request list counts are missing");
	check(has("geometry semaphore 96007900: value -1 waiters 1 first_waiter 01000005\n"), "the worker's semaphore facts are missing");
	const auto manager_line = text.substr(0, text.find('\n'));
	check(manager_line.size() - manager_line.rfind(' ') - 1 == manager_bytes * 2, "the manager image is not 0xa0 bytes");
	put(manager, 8, 0xffffffffu);
	check(geometry_text(manager, pending, requests, {}).find("busy -1 ") != std::string::npos, "a negative busy count read as unsigned");
	const auto missing = geometry_text({}, {}, {}, {});
	check(missing ==
			  "geometry manager 10742880: unreadable\ngeometry pending 107468e0: unreadable\ngeometry requests 10748114: unreadable\n"
			  "geometry semaphore: unreadable\n",
		"an unreadable source was invented or dropped");
	// The draw manager's drain waits for its 64-bit event (draw_event_offset) to be zero.
	draw_image draw{};
	put(draw, draw_event_offset, 0);
	put(draw, draw_event_offset + 4, 1);
	const auto draw_line = draw_text(draw);
	check(draw_line.starts_with("draw manager 1074be80: event 1 bytes "), "the draw manager line lost its event");
	check(draw_line.size() - draw_line.rfind(' ') - 2 == draw_bytes * 2, "the draw manager image is not 0xb0 bytes");
	check(draw_text({}) == "draw manager 1074be80: unreadable\n", "an unreadable draw manager was invented");
}
