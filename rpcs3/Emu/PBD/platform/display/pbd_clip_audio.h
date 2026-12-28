#pragma once

#include <cerrno>
#include <memory>

extern "C"
{
#include <libavcodec/avcodec.h>
}

namespace pbd::clips
{
	template <class Receive, class Consume>
	int drain_audio_packets(Receive receive, Consume consume)
	{
		const auto release = [](AVPacket* packet)
		{
			av_packet_free(&packet);
		};
		std::unique_ptr<AVPacket, decltype(release)> encoded(av_packet_alloc(), release);
		if (!encoded)
			return AVERROR(ENOMEM);
		for (;;)
		{
			const int result = receive(encoded.get());
			if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
				return 0;
			if (result < 0)
				return result;
			consume(*encoded);
		}
	}

	class audio_track
	{
		static void release(AVCodecParameters* parameters) noexcept
		{
			avcodec_parameters_free(&parameters);
		}

		// The saver reads this copy while the recorder feeds the encoder.
		std::unique_ptr<AVCodecParameters, decltype(&release)> format{nullptr, release};

	public:
		bool capture(const AVCodecContext& encoder) noexcept
		{
			decltype(format) copy{avcodec_parameters_alloc(), release};
			if (!copy || avcodec_parameters_from_context(copy.get(), &encoder) < 0)
				return false;
			format.swap(copy);
			return true;
		}

		explicit operator bool() const noexcept
		{
			return format != nullptr;
		}

		bool copy_to(AVCodecParameters& stream) const noexcept
		{
			return format && avcodec_parameters_copy(&stream, format.get()) >= 0;
		}
	};
} // namespace pbd::clips
