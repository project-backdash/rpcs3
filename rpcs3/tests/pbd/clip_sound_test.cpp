#include "pbd_test.h"
#include "Emu/PBD/core/display/pbd_clip_sound_queue.h"
#include "Emu/PBD/platform/display/pbd_clip_sound.h"
#include "util/video_provider.h"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

extern atomic_t<recording_mode> g_recording_mode;

using pbd::test::check;

namespace
{
	using namespace pbd::clips;

	constexpr std::uint32_t block_samples = 256;

	sound_block block_at(std::uint64_t number, float level = 0.25f)
	{
		sound_block block;
		block.timestamp_us = number * block_samples * 1'000'000 / 48000;
		block.samples = block_samples;
		block.channels = 2;
		const std::vector<float> values(block_samples * 2, level);
		const auto* bytes = reinterpret_cast<const std::uint8_t*>(values.data());
		block.bytes.assign(bytes, bytes + values.size() * sizeof(float));
		return block;
	}

	// A lock that is free only when the test says so.
	struct switched_lock
	{
		bool free = true;
		void lock() {}
		void unlock() {}
		bool try_lock() const
		{
			return free;
		}
	};
} // namespace

PBD_TEST(PbdClipSound, ABusyLockCostsNoSound)
{
	sound_queue queue;
	switched_lock lock;
	lock.free = false;
	check(queue.offer(block_at(0), lock) && queue.offer(block_at(1), lock) && !queue.ready(), "held back, not dropped");
	lock.free = true;
	check(queue.offer(block_at(2), lock) && queue.ready());
	const auto blocks = queue.take();
	check(blocks.size() == 3 && !queue.ready());
	for (std::size_t i = 0; i < blocks.size(); ++i)
		check(blocks[i].timestamp_us == block_at(i).timestamp_us && !blocks[i].lost, "in the order they were heard");
}

PBD_TEST(PbdClipSound, SoundThatHadToBeDroppedIsCounted)
{
	sound_queue queue;
	switched_lock lock;
	std::uint64_t next = 0;
	while (queue.offer(block_at(next), lock))
		check(++next < 1000, "a queue nobody empties must stay bounded");
	check(!queue.offer(block_at(next + 1), lock));
	std::uint64_t taken = 0;
	std::uint32_t lost = 0;
	for (std::uint64_t i = next + 2; i < next + 200; ++i)
	{
		for (const auto& block : queue.take())
		{
			taken += block.samples + block.lost;
			lost += block.lost;
			check(block.timestamp_us == block_at((taken - block.samples) / block_samples).timestamp_us, "a block's place follows from what came before");
		}
		queue.offer(block_at(i), lock);
	}
	check(lost >= 2 * block_samples, "the dropped blocks are told");
}

PBD_TEST(PbdClipSound, SoundAfterAGapStaysWhereItWasHeard)
{
	const auto end_of = [](std::uint64_t first_missing, std::uint64_t missing)
	{
		sound_encoder encoder;
		encoder.open(2, 48000);
		std::int64_t end = -1'000'000;
		std::uint32_t lost = 0;
		for (std::uint64_t i = 0; i < 200; ++i)
		{
			if (i >= first_missing && i < first_missing + missing)
			{
				lost += block_samples;
				continue;
			}
			auto block = block_at(i);
			block.lost = std::exchange(lost, 0);
			encoder.encode(block, [&](packet_ptr packet)
				{
					check(packet->audio && packet->time_us >= end - 1000, "packets follow one another");
					end = packet->time_us + packet->duration_us;
				});
		}
		return end;
	};
	const auto whole = end_of(0, 0);
	check(whole > 900'000, "about a second of sound was encoded");
	check(end_of(60, 10) == whole, "50 ms of missing sound do not move the rest");
}

PBD_TEST(PbdClipSound, TwoSoundBlocksAtOnceBothReachTheRecorder)
{
	struct sink final : utils::video_sink
	{
		unsigned blocks = 0;
		sink()
		{
			use_internal_audio = true;
		}
		void stop(bool) override {}
		void pause(bool) override {}
		void resume() override {}
		bool needs_every_sample() const override
		{
			return true;
		}
		bool offer_samples(const u8*, u32, u16, usz) override
		{
			++blocks;
			return true;
		}
	};
	const auto recorder = std::make_shared<sink>();
	utils::video_provider provider;
	check(provider.set_video_sink(recorder, recording_mode::rpcs3));
	g_recording_mode = recording_mode::rpcs3;
	const auto block = block_at(0);
	for (unsigned i = 0; i < 8; ++i)
		provider.present_samples(block.bytes.data(), block.samples, block.channels);
	check(recorder->blocks == 8);
	provider.set_video_sink(nullptr, recording_mode::rpcs3);
}
