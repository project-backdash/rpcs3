#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_stall_metrics.h"

#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <set>
#include <thread>

using pbd::test::check;

PBD_TEST(PbdStallMetrics, BoundedConcurrentPublication)
{
	pbd::stall_metrics::queue<32> queue;
	std::atomic<unsigned> done{0}, accepted{0};
	std::array<std::jthread, 4> writers;
	for (unsigned writer = 0; writer < writers.size(); ++writer)
		writers[writer] = std::jthread([&, writer](std::stop_token stop)
			{
				for (unsigned n = 0; n < 1000 && !stop.stop_requested(); ++n)
				{
					pbd::stall_metrics::record row;
					row.detail = writer * 1000 + n;
					row.bytes = row.detail + 17;
					if (queue.push(row))
						accepted.fetch_add(1);
				}
				done.fetch_add(1);
			});
	std::set<std::uint64_t> seen;
	bool intact = true;
	const auto consume = [&](const pbd::stall_metrics::record& row)
	{
		intact &= row.bytes == row.detail + 17;
		intact &= seen.insert(row.detail).second;
	};
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (done.load() != writers.size() && std::chrono::steady_clock::now() < until)
		if (const auto row = queue.pop())
			consume(*row);
	const bool finished = done.load() == writers.size();
	if (!finished)
		for (auto& writer : writers)
			writer.request_stop();
	for (auto& writer : writers)
		writer.join();
	check(finished, "metric producers stopped making progress");
	while (const auto row = queue.pop())
		consume(*row);
	check(intact, "concurrent metric rows were torn or repeated");
	check(seen.size() == accepted.load() && seen.size() + queue.dropped() == 4000, "metric loss was not counted");
	for (unsigned repeat = 0; repeat < 10000; ++repeat)
	{
		check(queue.push({}), "drained metric storage could not be reused");
		check(queue.pop().has_value(), "reused metric slot was lost");
	}
}

PBD_TEST(PbdStallMetrics, ThreeHoursOfConcurrentFramesAndDelayedWriter)
{
	// Four emitting threads, two observations per frame, and a writer delayed for five seconds of frames.
	constexpr unsigned frames = 3 * 60 * 60 * 60, batch = 5 * 60, producers = 4, sites = 2;
	auto queue = std::make_unique<pbd::stall_metrics::queue<4096>>();
	std::barrier ready(producers + 1), drained(producers + 1);
	std::array<std::thread, producers> threads;
	std::array<std::uint64_t, producers> cost{};
	std::atomic<bool> intact{true};
	for (unsigned producer = 0; producer < producers; ++producer)
		threads[producer] = std::thread([&, producer]
			{
				for (unsigned first = 0; first < frames; first += batch)
				{
					const auto begin = std::chrono::steady_clock::now();
					for (unsigned frame = first; frame < first + batch; ++frame)
						for (unsigned site = 0; site < sites; ++site)
						{
							pbd::stall_metrics::record row;
							row.thread = producer;
							row.boundary = frame;
							row.detail = site;
							row.bytes = frame * sites + site + 17;
							if (!queue->push(row))
								intact.store(false);
						}
					cost[producer] += static_cast<std::uint64_t>(std::chrono::nanoseconds(std::chrono::steady_clock::now() - begin).count());
					ready.arrive_and_wait();
					drained.arrive_and_wait();
				}
			});
	std::array<std::uint64_t, producers> next{};
	for (unsigned first = 0; first < frames; first += batch)
	{
		ready.arrive_and_wait();
		while (const auto row = queue->pop())
		{
			if (row->thread >= producers || row->boundary * sites + row->detail != next[row->thread]++ ||
				row->bytes != row->boundary * sites + row->detail + 17)
				intact.store(false);
		}
		drained.arrive_and_wait();
	}
	for (auto& thread : threads)
		thread.join();
	std::uint64_t total_cost = 0;
	for (unsigned producer = 0; producer < producers; ++producer)
	{
		intact.store(intact.load() && next[producer] == frames * sites);
		total_cost += cost[producer];
	}
	std::printf("trace publication: %u rows, %llu ns total, %llu ns/row, %llu dropped\n", frames * producers * sites,
		static_cast<unsigned long long>(total_cost), static_cast<unsigned long long>(total_cost / (frames * producers * sites)),
		static_cast<unsigned long long>(queue->dropped()));
	check(intact.load() && queue->dropped() == 0, "concurrent frame observations were dropped without exhausting the ring");
}

PBD_TEST(PbdStallMetrics, FullRingKeepsAllRetainedRowsAndCountsOnlyOverflow)
{
	pbd::stall_metrics::queue<4> queue;
	for (unsigned n = 0; n < 4; ++n)
	{
		pbd::stall_metrics::record row;
		row.detail = n;
		check(queue.push(row), "empty ring capacity was unavailable");
	}
	check(!queue.push({}) && queue.dropped() == 1, "overflow overwrote a retained observation");
	for (unsigned n = 0; n < 4; ++n)
	{
		const auto row = queue.pop();
		check(row && row->detail == n, "overflow changed retained frame order");
	}
	check(!queue.pop(), "drained ring retained an extra observation");
	check(queue.push({}) && queue.pop() && queue.dropped() == 1, "overflow permanently stalled a ring reservation");
}

PBD_TEST(PbdStallMetrics, TerminalDrainFinishesEveryReservedRowBeforeTheFooter)
{
	auto queue = std::make_unique<pbd::stall_metrics::queue<16384>>();
	for (unsigned n = 0; n < 10000; ++n)
	{
		pbd::stall_metrics::record row;
		row.boundary = n;
		check(queue->push(row), "terminal backlog did not fit the ring");
	}
	unsigned next = 0;
	const auto write = [&](const pbd::stall_metrics::record& row)
	{
		check(row.boundary == next++, "terminal drain omitted or repeated a frame");
	};
	check(queue->consume(write, 512) == 512, "ordinary writer batch did not respect its bound");
	queue->close();
	check(!queue->push({}), "closed output admitted an observation after its footer");
	check(queue->consume(write) == 9488 && next == 10000 && !queue->pop() && queue->dropped() == 0,
		"footer hid a backlog larger than the ordinary 8192-row batch");
	queue->boundary(9876);
	queue->restart();
	check(queue->boundary() == 0 && !queue->pop(), "a boot scope inherited a boundary or row from the last game");
	check(queue->push({}) && queue->pop() && queue->dropped() == 0, "resident restart inherited the preceding trace closure");
}

PBD_TEST(PbdStallMetrics, ResidentBootsRefreshEnablementAndOutputAttempt)
{
	pbd::stall_metrics::generation_flag enabled, output;
	unsigned settings_reads = 0, output_attempts = 0;
	for (std::uint64_t generation = 1; generation <= 300; ++generation)
	{
		const bool requested = generation % 3 != 1; // Practice/no trace, then two independently rooted matched boots.
		const bool writable = generation % 11 != 0; // A failed output is retried only after another resident boot.
		for (unsigned frame = 0; frame < 120; ++frame)
		{
			check(enabled.get(generation, [&]
					  {
						  ++settings_reads;
						  return requested;
					  }) == requested,
				"a resident boot inherited the preceding environment's enablement");
			check(output.get(generation, [&]
					  {
						  ++output_attempts;
						  return writable;
					  }) == writable,
				"a resident boot failed to retry its own output or reused a preceding result");
		}
	}
	check(settings_reads == 300 && output_attempts == 300, "measurement setup grew or repeated per frame");
}
