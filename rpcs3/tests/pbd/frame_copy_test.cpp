#include "pbd_test.h"

#include "util/pbd_frame_copy.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>

using pbd::clips::frame_copy;
using pbd::test::check;

PBD_TEST(PbdFrameCopy, ACopiedPictureKeepsItsPixelsAndItsTime)
{
	std::vector<std::uint8_t> pixels(16, 42);
	auto lease = std::make_shared<std::atomic<bool>>(false);
	std::promise<bool> result;
	auto completed = result.get_future();
	const auto deliver = [&](std::vector<std::uint8_t>&& bytes, unsigned pitch, unsigned w, unsigned h, bool bgra, std::uint64_t time)
	{
		result.set_value(bytes == pixels && pitch == 8 && w == 2 && h == 2 && bgra && time == 123);
	};
	const auto lose = [&]
	{
		result.set_value(false);
	};
	frame_copy copy;
	copy.offer(pixels.data(), 8, 2, 2, true, 123, lease, deliver, lose);
	const auto ready = completed.wait_for(std::chrono::seconds(10));
	copy.stop();
	check(ready == std::future_status::ready, "the worker delivers within its deadline");
	check(completed.get(), "the worker preserves pixels and capture time");
	check(!lease->load(), "shutdown must release mapped-buffer readers");
}

PBD_TEST(PbdFrameCopy, PicturesFinishedTogetherAreAllCopiedInOrder)
{
	const std::vector<std::uint8_t> pixels(16, 42);
	// One fence check can finish several presented frames; offered back to back, every one is copied, in order.
	std::vector<std::shared_ptr<std::atomic<bool>>> leases;
	std::mutex delivered_mutex;
	std::vector<std::uint64_t> delivered;
	std::promise<void> all;
	auto all_completed = all.get_future();
	const auto deliver = [&](std::vector<std::uint8_t>&&, unsigned, unsigned, unsigned, bool, std::uint64_t value)
	{
		std::lock_guard lock(delivered_mutex);
		delivered.push_back(value);
		if (delivered.size() == 4)
			all.set_value();
	};
	std::atomic<int> lost = 0;
	const auto lose = [&]
	{
		++lost;
	};
	frame_copy burst;
	for (std::uint64_t time = 1; time <= 4; ++time)
	{
		leases.push_back(std::make_shared<std::atomic<bool>>(false));
		burst.offer(pixels.data(), 8, 2, 2, true, time, leases.back(), deliver, lose);
	}
	const auto all_ready = all_completed.wait_for(std::chrono::seconds(10));
	burst.stop();
	check(all_ready == std::future_status::ready, "all queued frames deliver within their deadline");
	check(delivered == std::vector<std::uint64_t>{1, 2, 3, 4}, "queued frames keep presentation order");
	check(!lost, "frames finished together must all queue");
	burst.offer(pixels.data(), 8, 2, 2, true, 5, leases.front(), deliver, lose);
	check(lost == 1, "a frame offered to a stopped copier is lost");
}

PBD_TEST(PbdFrameCopy, ALostPictureIsCountedOnceAndLeavesANewerOneAlone)
{
	const std::vector<std::uint8_t> pixels(16, 42);
	const auto lease = std::make_shared<std::atomic<bool>>(false);
	std::atomic<int> lost = 0;
	const auto lose = [&]
	{
		++lost;
	};
	const auto refuse = [&](auto&&...)
	{
		// The renderer has filled the readback again and lent it before the clip turned the first copy away.
		check(!lease->exchange(true), "the readback is free as soon as it is copied");
		throw std::runtime_error("no room in the clip");
	};
	frame_copy copy;
	copy.offer(pixels.data(), 8, 2, 2, true, 1, lease, refuse, lose);
	copy.stop();
	check(lost == 1 && lease->load(), "the newer picture is still lent");
}
