#pragma once

// The clip recorder's sound: the game's samples in, AAC packets out.
#include "Emu/PBD/core/display/pbd_clip_buffer.h"
#include "Emu/PBD/core/display/pbd_clip_sound_queue.h"
#include "Emu/PBD/platform/display/pbd_clip_audio.h"

#include <cstdint>
#include <functional>

struct AVAudioFifo;
struct SwrContext;

namespace pbd::clips
{
	// Used by one thread, except track(). A step that fails throws; close() is safe after any of them.
	class sound_encoder
	{
		AVCodecContext* m_codec = nullptr;
		SwrContext* m_resampler = nullptr;
		AVAudioFifo* m_fifo = nullptr;
		audio_track m_track;
		unsigned m_channels = 0, m_rate = 0;
		std::int64_t m_start = -1, m_samples = 0;

		void add(const std::uint8_t* samples, int length);
		void encode_waiting(const std::function<void(packet_ptr)>& deliver, bool finishing = false);
		void receive(const std::function<void(packet_ptr)>& deliver);

	public:
		sound_encoder() = default;
		sound_encoder(const sound_encoder&) = delete;
		sound_encoder& operator=(const sound_encoder&) = delete;
		~sound_encoder();
		// The game's own channels and sample rate; no channels means a game without sound.
		void open(unsigned channels, unsigned sample_rate);
		void close();
		// What a file needs to know of the stream. It stays as open() left it.
		const audio_track& track() const noexcept
		{
			return m_track;
		}
		void encode(const sound_block& value, const std::function<void(packet_ptr)>& deliver);
		void finish(const std::function<void(packet_ptr)>& deliver);
	};
} // namespace pbd::clips
