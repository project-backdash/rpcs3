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

} // namespace

PBD_TEST(PbdClipSound, ARefusedAudioCopyCostsOneBlock)
{
	sound_queue queue;
	check(!queue.copy_samples(block_samples, []() -> sound_block { throw std::bad_alloc{}; }));
	check(!queue.ready());
	check(queue.copy_samples(block_samples, [] { return block_at(1); }));
	const auto blocks = queue.take(false);
	check(blocks.size() == 1 && blocks.front().lost == block_samples);
}

PBD_TEST(PbdClipSound, StopCollectsTheLastAcceptedBlockWithoutAnotherOffer)
{
	sound_queue queue;
	check(queue.offer(block_at(0)) && queue.offer(block_at(1)));
	const auto blocks = queue.take(false);
	check(blocks.size() == 2 && !queue.ready() && !queue.offer(block_at(2)));
	check(queue.take(true).empty() && queue.offer(block_at(3)));
	check(queue.take().front().timestamp_us == block_at(3).timestamp_us);
}

PBD_TEST(PbdClipSound, StopDrainsShortAudioAndTheNextStreamStillWorks)
{
	sound_encoder encoder;
	encoder.open(2, 48000);
	std::int64_t end = -1;
	const auto accept = [&](packet_ptr packet)
	{
		check(packet->audio && packet->time_us >= end - 1);
		end = packet->time_us + packet->duration_us;
	};
	for (unsigned i = 0; i < 2; ++i)
	{
		encoder.encode(block_at(i), accept);
		encoder.finish(accept);
		check(end >= static_cast<std::int64_t>(block_at(i + 1).timestamp_us) - 1);
	}
}

PBD_TEST(PbdClipSound, SoundThatHadToBeDroppedIsCounted)
{
	sound_queue queue;
	std::uint64_t next = 0;
	while (queue.offer(block_at(next)))
		check(++next < 1000, "a queue nobody empties must stay bounded");
	check(!queue.offer(block_at(next + 1)));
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
		queue.offer(block_at(i));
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
		encoder.finish([&](packet_ptr packet) { end = packet->time_us + packet->duration_us; });
		return end;
	};
	const auto whole = end_of(0, 0);
	check(whole > 900'000, "about a second of sound was encoded");
	check(end_of(0, 10) == whole, "the first surviving timestamp already includes the missing blocks");
	check(end_of(60, 10) == whole, "50 ms of missing sound do not move the rest");
}

PBD_TEST(PbdClipSound, TwoSoundBlocksAtOnceBothReachTheRecorder)
{
	struct sink final : utils::video_sink
	{
		std::vector<s64> timestamps;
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
		bool offer_samples(const u8*, u32, u16, usz timestamp) override
		{
			timestamps.push_back(get_audio_pts(timestamp));
			return true;
		}
	};
	const auto recorder = std::make_shared<sink>();
	utils::video_provider provider;
	check(provider.set_video_sink(recorder, recording_mode::rpcs3));
	g_recording_mode = recording_mode::rpcs3;
	const auto block = block_at(0);
	for (const u64 time : {10000u, 10000u, 20000u})
		provider.present_samples(block.bytes.data(), block.samples, block.channels, time);
	check(recorder->timestamps == std::vector<s64>{0, 0, recorder->get_audio_pts(10000)} && recorder->timestamps.back() > 0);
	provider.set_video_sink(nullptr, recording_mode::rpcs3);
}

PBD_TEST(PbdClipSound, AWorkingEncoderCannotRequestUnsupportedReadbacks)
{
	struct sink final : utils::video_sink
	{
		bool notified = false;
		sink() { use_internal_video = true; }
		void stop(bool) override {}
		void pause(bool) override {}
		void resume() override {}
		bool asynchronous_capture() const override { return true; }
		void readback_unavailable() override { notified = true; }
	};
	for (bool renderer_first : {false, true})
	{
		utils::video_provider provider;
		const auto recorder = std::make_shared<sink>();
		if (renderer_first)
			provider.disable_async_capture();
		check(provider.set_video_sink(recorder, recording_mode::rpcs3));
		if (!renderer_first)
		{
			check(provider.can_consume_frame());
			provider.disable_async_capture();
		}
		check(recorder->notified && !provider.can_consume_frame());
	}
}
