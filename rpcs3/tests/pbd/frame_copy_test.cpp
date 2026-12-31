#include "pbd_test.h"
#include "failing_allocations.h"
#include "release_on_exit.h"

#include "util/pbd_frame_copy.h"
#include "Emu/PBD/core/session/pbd_diagnostic_budget.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <stdexcept>
#include <utility>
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

PBD_TEST(PbdFrameCopy, AThrowingLossCallbackCannotStopTheCopyWorker)
{
	const std::vector<std::uint8_t> pixels(16);
	const auto lease = std::make_shared<std::atomic<bool>>(false);
	unsigned losses = 0;
	frame_copy copy;
	copy.offer(pixels.data(), 8, 2, 2, true, 1, lease, [](auto&&...)
		{
			throw std::bad_alloc();
		},
		[&]
		{
			++losses;
			throw std::bad_alloc();
		});
	copy.stop();
	check(losses == 1 && !lease->load());
}

PBD_TEST(PbdFrameCopy, ARefusedWorkerOrJobLeavesTheReadbackFree)
{
	struct no_space
	{
		no_space() = default;
		no_space(const no_space&)
		{
			throw std::bad_alloc();
		}
		void operator()(std::vector<std::uint8_t>&&, unsigned, unsigned, unsigned, bool, std::uint64_t) const {}
	};
	const std::vector<std::uint8_t> pixels(16);
	const auto lease = std::make_shared<std::atomic<bool>>(false);
	unsigned lost = 0, delivered = 0;
	const auto lose = [&]
	{
		++lost;
	};
	const auto send = [&](auto&&...)
	{
		++delivered;
	};
	frame_copy copy;
	copy.offer(pixels.data(), 8, 2, 2, true, 1, lease, send, lose, [](frame_copy&) -> std::thread
		{
			throw std::runtime_error("no worker");
		});
	check(lost == 1 && !lease->load());
	copy.offer(pixels.data(), 8, 2, 2, true, 2, lease, no_space{}, lose);
	check(lost == 2 && !lease->load());
	copy.offer(pixels.data(), 8, 2, 2, true, 3, lease, send, lose);
	copy.stop();
	check(lost == 2 && delivered == 1 && !lease->load());
}

PBD_TEST(PbdFrameCopy, AFailedOldestFenceRetiresOnlyItsOwnReadback)
{
	using pbd::clips::fence_status;
	struct slot
	{
		int* ready;
		int time_us;
	};
	int first = 1, second = 2;
	std::array slots{std::make_unique<slot>(slot{&second, 20}), std::make_unique<slot>(slot{&first, 10})};
	int losses = 0, delivered = 0;
	auto status = fence_status::pending;
	const auto resolve = [&]
	{
		pbd::clips::resolve_readbacks(slots, [&](int* fence)
			{
				return fence == &first ? status : fence_status::ready;
			},
			[&](slot& item)
			{
				delivered += item.time_us;
			},
			[&]
			{
				++losses;
			});
	};
	resolve();
	check(!losses && !delivered && slots[1], "a timeout keeps both frames in order");
	status = fence_status::failed;
	resolve();
	check(losses == 1 && !slots[1] && slots[0] && !slots[0]->ready && delivered == 20, "drain the later frame");
}

PBD_TEST(PbdFrameCopy, AnUnmappedSlotReleasesItsStorageBeforeReuse)
{
	int released = 0;
	const auto release = [&]
	{
		++released;
	};
	check(!pbd::clips::keep_mapping(nullptr, release));
	check(!pbd::clips::keep_mapping(nullptr, release));
	check(pbd::clips::keep_mapping(&released, release) && released == 2);
}

PBD_TEST(PbdFrameCopy, APictureStillLentOrPastTheQueueIsLost)
{
	const std::vector<std::uint8_t> pixels(16);
	const auto lent = std::make_shared<std::atomic<bool>>(true), free = std::make_shared<std::atomic<bool>>(false);
	std::atomic<unsigned> lost = 0, delivered = 0;
	const auto lose = [&]
	{
		++lost;
	};
	std::promise<void> inside, let_go;
	const auto held = let_go.get_future().share();
	const auto deliver = [&](auto&&...)
	{
		if (++delivered == 1)
		{
			inside.set_value();
			held.wait();
		}
	};
	frame_copy copy;
	copy.offer(pixels.data(), 8, 2, 2, true, 1, lent, deliver, lose);
	const unsigned lent_lost = lost;
	copy.offer(pixels.data(), 8, 2, 2, true, 2, free, deliver, lose);
	pbd::test::release_on_exit release([&]
		{
			let_go.set_value();
		});
	check(inside.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready, "copy worker never took the first frame");
	// The worker is busy with the first picture. The queue takes `capacity` more and refuses the next.
	for (std::size_t k = 0; k <= frame_copy::capacity; ++k)
		copy.offer(pixels.data(), 8, 2, 2, true, 3 + k, std::make_shared<std::atomic<bool>>(false), deliver, lose);
	const unsigned queue_lost = lost - lent_lost;
	release.finish();
	copy.stop();
	check(lent_lost == 1 && lent->load(), "a readback that a copy still reads is not lent twice");
	check(queue_lost == 1 && delivered == 1 + frame_copy::capacity, "a full queue loses only the picture past it");
}

PBD_TEST(PbdFrameCopy, ARefusedClipReadbackIsDroppedAndTheNextFrameGetsOne)
{
	enum class refusal
	{
		slot,
		storage,
		thrown,
		mapping,
		none
	};
	static refusal now;
	static int stored;
	struct slot
	{
		const void* mapped = nullptr;
		std::shared_ptr<std::atomic<bool>> copying = std::make_shared<std::atomic<bool>>(false);
		unsigned width = 0, height = 0;
		bool pending = false, holds = false;
		slot()
		{
			if (now == refusal::slot)
				throw std::bad_alloc{};
		}
		void release()
		{
			stored -= holds;
			holds = false;
			mapped = nullptr;
		}
	};
	const auto store = [](slot& item)
	{
		if (now == refusal::thrown)
			throw std::bad_alloc{};
		if (now == refusal::storage)
			return false;
		++stored;
		item.holds = true;
		item.mapped = now == refusal::mapping ? nullptr : &stored;
		return true;
	};
	pbd::clips::readback_ring<slot> ring;
	stored = 0;
	for (const auto refused : {refusal::slot, refusal::storage, refusal::thrown, refusal::mapping})
	{
		now = refused;
		check(!ring.prepare(2, 1280, 720, store) && !stored, "a refused frame keeps nothing");
	}
	now = refusal::none;
	auto* first = ring.prepare(2, 1280, 720, store);
	check(first && stored == 1);
	first->pending = true;
	auto* second = ring.prepare(2, 1280, 720, store);
	check(second && second != first && stored == 2);
	second->copying->store(true);
	check(!ring.prepare(2, 1280, 720, store) && stored == 2, "no slot is lent twice");
	first->pending = false;
	check(ring.prepare(2, 1280, 720, store) == first && stored == 2, "storage of the same size is kept");
	now = refusal::storage;
	check(!ring.prepare(2, 1920, 1080, store) && stored == 1, "a refused larger frame leaves no storage of the old size");
	now = refusal::none;
	check(ring.prepare(2, 1920, 1080, store) == first && first->width == 1920 && stored == 2);
}

PBD_TEST(PbdFrameCopy, SkipOrdinaryReadbackWhenTheImageCannotFit)
{
	using pbd::frame_presentation::fits_present_image;
	constexpr auto limit = pbd::diagnostics::player_limits[4];
	check(!fits_present_image(1920, 1080, limit));
	check(fits_present_image(1280, 720, limit));
	check(fits_present_image(1920, 1080, limit * 2));
	check(!fits_present_image(1024, 1024, limit), "the marker also counts");
	check(fits_present_image(1024, 1023, limit));
	check(!fits_present_image(0, 720, limit) && !fits_present_image(4097, 1, limit));
}

PBD_TEST(PbdFrameCopy, FirstReadbackAllocationsCannotStopPresentation)
{
	for (int fail = 0; fail < 4; ++fail)
	{
		unsigned dropped = 0;
		const bool submitted = pbd::clips::submit_readback([&]
			{
				for (int allocation = 0; allocation < 3; ++allocation) // texture, slot, lease
					if (allocation == fail)
						throw std::bad_alloc{};
				return true;
			});
		if (!submitted)
			++dropped;
		check(dropped == (fail < 3 ? 1u : 0u));
	}
}

PBD_TEST(PbdFrameCopy, ScreenshotReservesHostAndMappedStorageBeforeRecording)
{
	struct staging
	{
		int* unmapped = nullptr;
		bool create(int refusal, std::size_t)
		{
			if (refusal == 2)
				throw std::bad_alloc{};
			return refusal != 1;
		}
		const void* map(std::size_t)
		{
			return unmapped;
		}
		void unmap()
		{
			++*unmapped;
		}
	};

	for (int refusal = 0; refusal <= 4; ++refusal)
	{
		int unmapped = 0;
		bool ready;
		{
			pbd::clips::synchronous_readback<staging> shot;
			if (refusal != 3)
				shot.pixels.unmapped = &unmapped;
			{
				pbd::test::failing_allocations fail_host(refusal == 4 ? 4096 : 8192);
				ready = pbd::clips::submit_readback([&]
					{
						return shot.prepare(refusal, 4096);
					});
			}
			check(ready == (refusal == 0));
			if (ready)
				check(shot.frame.size() == 4096 && shot.mapped && !unmapped);
		}
		check(unmapped == (ready ? 1 : 0), "a later overlay refusal also releases the mapping");
	}
}
