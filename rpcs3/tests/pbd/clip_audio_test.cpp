#include "pbd_test.h"
#include "Emu/PBD/platform/display/pbd_clip_audio.h"

extern "C"
{
#include <libavutil/buffer.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
}

#include <cstdint>
#include <memory>
#include <new>

using pbd::test::check;

PBD_TEST(PbdClipAudio, ASavedClipKeepsTheAudioFormatFromEncoderStartup)
{
	pbd::clips::audio_track track;
	check(!track);
	const auto close = [](AVCodecContext* context)
	{
		avcodec_free_context(&context);
	};
	std::unique_ptr<AVCodecContext, decltype(close)> encoder(avcodec_alloc_context3(nullptr), close);
	check(encoder);
	encoder->codec_type = AVMEDIA_TYPE_AUDIO;
	encoder->codec_id = AV_CODEC_ID_AAC;
	encoder->sample_rate = 48000;
	encoder->sample_fmt = AV_SAMPLE_FMT_FLTP;
	encoder->bit_rate = 192000;
	encoder->frame_size = 1024;
	encoder->initial_padding = 1024;
	encoder->extradata = static_cast<std::uint8_t*>(av_mallocz(2 + AV_INPUT_BUFFER_PADDING_SIZE));
	check(encoder->extradata);
	encoder->extradata_size = 2;
	encoder->extradata[0] = 0x11;
	encoder->extradata[1] = 0x90;
	av_channel_layout_default(&encoder->ch_layout, 2);
	check(track.capture(*encoder));
	// A save reads the captured format even if the encoder changes before the file opens.
	encoder->sample_rate = 44100;
	encoder->extradata[0] = 0x12;
	encoder->initial_padding = 0;
	const auto release = [](AVCodecParameters* stream)
	{
		avcodec_parameters_free(&stream);
	};
	std::unique_ptr<AVCodecParameters, decltype(release)> stream(avcodec_parameters_alloc(), release);
	check(stream && track.copy_to(*stream));
	check(stream->codec_id == AV_CODEC_ID_AAC && stream->ch_layout.nb_channels == 2);
	check(stream->sample_rate == 48000, "the saver read the encoder's current sample rate");
	check(stream->codec_type == AVMEDIA_TYPE_AUDIO && stream->format == AV_SAMPLE_FMT_FLTP);
	check(stream->bit_rate == 192000 && stream->frame_size == 1024 && stream->initial_padding == 1024);
	check(stream->extradata_size == 2 && stream->extradata);
	check(stream->extradata[0] == 0x11 && stream->extradata[1] == 0x90);

	// Opening a second file must not inherit the first stream's edits.
	stream->extradata[1] = 0;
	stream->sample_rate = 32000;
	check(track.copy_to(*stream));
	check(stream->sample_rate == 48000 && stream->extradata_size == 2 && stream->extradata);
	check(stream->extradata[0] == 0x11 && stream->extradata[1] == 0x90);
}

PBD_TEST(PbdClipAudio, TheAudioEncoderReportsFailuresSeparatelyFromAnEmptyQueue)
{
	unsigned int packets = 0;
	const auto receive = [&](int result)
	{
		return pbd::clips::drain_audio_packets([result](AVPacket*)
			{
				return result;
			},
			[&](const AVPacket&)
			{
				++packets;
			});
	};
	check(receive(AVERROR(EAGAIN)) == 0);
	check(receive(AVERROR_EOF) == 0);
	check(receive(AVERROR(EINVAL)) == AVERROR(EINVAL), "the audio encoder discarded an error");
	check(packets == 0);
}

PBD_TEST(PbdClipAudio, AnAudioPacketIsReleasedWhenTheCopyFails)
{
	bool released = false;
	std::uint8_t byte = 0;
	AVPacket* pending = nullptr;
	const auto receive = [&](AVPacket* packet)
	{
		if (pending)
			return AVERROR_EOF;
		pending = packet;
		const auto release = [](void* flag, std::uint8_t*)
		{
			*static_cast<bool*>(flag) = true;
		};
		packet->buf = av_buffer_create(&byte, 1, release, &released, 0);
		check(packet->buf != nullptr);
		packet->data = packet->buf->data;
		packet->size = 1;
		return 0;
	};
	bool failed = false;
	try
	{
		pbd::clips::drain_audio_packets(receive, [](const AVPacket&)
			{
				throw std::bad_alloc{};
			});
	}
	catch (const std::bad_alloc&)
	{
		failed = true;
	}
	const bool released_on_failure = released;
	if (!released)
		av_packet_free(&pending);
	check(failed && released_on_failure, "the failed copy left a packet in the recorder");
}
