#include "stdafx.h"
#include <memory>
#include "Emu/PBD/platform/display/pbd_clip_sound.h"
#include "Emu/PBD/platform/display/pbd_clip_checks.h"
#include "Emu/PBD/platform/display/pbd_clip_writer.h"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
}

namespace pbd::clips
{
	sound_encoder::~sound_encoder()
	{
		close();
	}
	void sound_encoder::close()
	{
		if (m_fifo)
			av_audio_fifo_free(m_fifo);
		m_fifo = nullptr;
		swr_free(&m_resampler);
		avcodec_free_context(&m_codec);
	}
	void sound_encoder::open(unsigned channels, unsigned sample_rate)
	{
		if (!channels)
			return;
		m_channels = channels;
		m_rate = sample_rate;
		m_start = -1;
		const auto* codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
		require(codec);
		m_codec = avcodec_alloc_context3(codec);
		require(m_codec);
		m_codec->sample_rate = 48000;
		m_codec->sample_fmt = AV_SAMPLE_FMT_FLTP;
		m_codec->bit_rate = 192000;
		av_channel_layout_default(&m_codec->ch_layout, 2);
		m_codec->time_base = {1, 48000};
		m_codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
		check_codec(avcodec_open2(m_codec, codec, nullptr));
		// The saver can still be reading the original track when the next stream starts.
		if (!m_track)
			require(m_track.capture(*m_codec));
		AVChannelLayout input;
		av_channel_layout_default(&input, channels);
		const auto result = swr_alloc_set_opts2(&m_resampler, &m_codec->ch_layout, m_codec->sample_fmt, m_codec->sample_rate,
			&input, AV_SAMPLE_FMT_FLT, sample_rate, 0, nullptr);
		av_channel_layout_uninit(&input);
		check_codec(result);
		check_codec(swr_init(m_resampler));
		m_fifo = av_audio_fifo_alloc(m_codec->sample_fmt, 2, m_codec->frame_size * 4);
		require(m_fifo);
	}
	void sound_encoder::encode(const sound_block& value, const std::function<void(packet_ptr)>& deliver)
	{
		if (!m_codec || value.channels != m_channels)
			return;
		if (m_start < 0)
		{
			// Opening silence precedes the first accepted block. Its timestamp already includes the gap.
			m_start = std::max<s64>(0, static_cast<s64>(value.timestamp_us) - av_rescale(value.lost, 1'000'000, m_rate));
			m_samples = 0;
		}
		const auto expected = m_start + av_rescale(m_samples + av_audio_fifo_size(m_fifo), 1'000'000, m_codec->sample_rate);
		if (static_cast<s64>(value.timestamp_us) > expected + 100'000)
		{
			av_audio_fifo_reset(m_fifo);
			swr_close(m_resampler);
			check_codec(swr_init(m_resampler));
			m_start = value.timestamp_us;
			m_samples = 0;
		}
		else if (value.lost)
		{
			// The packets follow one another without gaps, so missing sound becomes silence of the same length.
			const std::vector<u8> silence(std::size_t{value.lost} * m_channels * sizeof(float));
			add(silence.data(), value.lost);
		}
		add(value.bytes.data(), value.samples);
		encode_waiting(deliver);
	}
	void sound_encoder::add(const u8* samples, int length)
	{
		u8** converted = nullptr;
		const int capacity = swr_get_out_samples(m_resampler, length);
		if (!length && !capacity)
			return;
		check_codec(av_samples_alloc_array_and_samples(&converted, nullptr, 2, capacity, m_codec->sample_fmt, 0));
		const u8* source[]{samples};
		const int count = swr_convert(m_resampler, converted, capacity, samples ? source : nullptr, length);
		if (count < 0)
		{
			av_freep(&converted[0]);
			av_freep(&converted);
			check_codec(count);
		}
		const int written = av_audio_fifo_write(m_fifo, reinterpret_cast<void**>(converted), count);
		av_freep(&converted[0]);
		av_freep(&converted);
		require(written == count);
	}
	void sound_encoder::finish(const std::function<void(packet_ptr)>& deliver)
	{
		if (!m_codec || m_start < 0)
			return;
		add(nullptr, 0);
		encode_waiting(deliver, true);
		check_codec(avcodec_send_frame(m_codec, nullptr));
		receive(deliver);
		close();
		open(m_channels, m_rate);
	}

	void sound_encoder::encode_waiting(const std::function<void(packet_ptr)>& deliver, bool finishing)
	{
		while (av_audio_fifo_size(m_fifo) >= (finishing ? 1 : m_codec->frame_size))
		{
			const auto release = [](AVFrame* value)
			{
				av_frame_free(&value);
			};
			const std::unique_ptr<AVFrame, decltype(release)> owner(av_frame_alloc(), release);
			AVFrame* frame = owner.get();
			require(frame);
			frame->format = m_codec->sample_fmt;
			frame->sample_rate = m_codec->sample_rate;
			check_codec(av_channel_layout_copy(&frame->ch_layout, &m_codec->ch_layout));
			frame->nb_samples = std::min(av_audio_fifo_size(m_fifo), m_codec->frame_size);
			frame->pts = av_rescale(m_start, m_codec->sample_rate, 1'000'000) + m_samples;
			check_codec(av_frame_get_buffer(frame, 0));
			const int read = av_audio_fifo_read(m_fifo, reinterpret_cast<void**>(frame->data), frame->nb_samples);
			require(read == frame->nb_samples);
			check_codec(avcodec_send_frame(m_codec, frame));
			m_samples += frame->nb_samples;
			receive(deliver);
		}
	}

	void sound_encoder::receive(const std::function<void(packet_ptr)>& deliver)
	{
		check_codec(drain_audio_packets(
			[this](AVPacket* packet)
			{
				return avcodec_receive_packet(m_codec, packet);
			},
			[&](AVPacket& encoded)
			{
				auto packet = std::make_shared<clips::packet>();
				packet->audio = true;
				packet->time_us = av_rescale_q(encoded.pts, m_codec->time_base, microseconds);
				packet->duration_us = av_rescale_q(encoded.duration, m_codec->time_base, microseconds);
				packet->bytes.assign(encoded.data, encoded.data + encoded.size);
				av_packet_unref(&encoded);
				// Encoder priming precedes the new stream and can overlap the previous clip.
				if (packet->time_us >= av_rescale_q(av_rescale(m_start, m_codec->sample_rate, 1'000'000), m_codec->time_base, microseconds))
					deliver(std::move(packet));
			}));
	}
} // namespace pbd::clips
