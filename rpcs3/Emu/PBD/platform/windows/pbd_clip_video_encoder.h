#pragma once

// The clip recorder's pictures: frames in, H.264 packets out of the graphics card's encoder.
#ifdef _WIN32
#include "Emu/PBD/core/display/pbd_clip_buffer.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"
#include "Emu/PBD/platform/windows/pbd_clip_frames.h"
#include "util/video_sink.h"

#include <functional>
#include <optional>
#include <vector>

struct SwsContext;

namespace pbd::clips
{
	// Media Foundation on the calling thread, from start() on. Everything made with it must be gone before this is.
	class media_foundation
	{
		bool m_com = false, m_started = false;

	public:
		media_foundation() = default;
		media_foundation(const media_foundation&) = delete;
		media_foundation& operator=(const media_foundation&) = delete;
		~media_foundation();
		// Throws where Windows has no Media Foundation.
		void start();
	};

	// Used by one thread. A step that fails throws; close() is safe after any of them.
	class video_encoder
	{
		template <class T>
		using ptr = Microsoft::WRL::ComPtr<T>;
		ptr<IMFTransform> m_encoder;
		ptr<IMFMediaEventGenerator> m_events;
		ptr<ID3D11Device> m_device;
		ptr<ID3D11DeviceContext> m_context;
		ptr<IMFDXGIDeviceManager> m_manager;
		input_frames m_surfaces;
		// Kept for encoders that leave output samples to the caller.
		ptr<IMFSample> m_output;
		DWORD m_output_size = 0;
		SwsContext* m_scaler = nullptr;
		display_shape::clip_size m_size{};
		unsigned m_input_credit = 0;
		unsigned m_encoding = 0; // frames whose packet is still to come
		std::optional<usz> m_keyframe_ms;
		bool m_gpu_input = false, m_draining = false, m_output_changed = false;

		void property(const GUID& key, unsigned value);
		void start(IMFActivate& choice, bool on_card);
		void release();
		HRESULT read_sample(ptr<IMFSample>& sample);
		packet_ptr read_packet();

	public:
		video_encoder() = default;
		video_encoder(const video_encoder&) = delete;
		video_encoder& operator=(const video_encoder&) = delete;
		~video_encoder();
		// Encodes pictures of `size` at 60 a second with the first of the computer's encoders that starts.
		void open(const display_shape::clip_size& size);
		void close();
		// False leaves the frame to the caller for later: the encoder has not asked for one yet, or it still holds every
		// pooled frame, and a released one comes back to the pool a moment after the release.
		bool submit(const utils::video_sink::encoder_frame& value);
		// Hands over the packets that are ready.
		void pump(const std::function<void(packet_ptr)>& deliver);
		// Ask for any buffered pictures without feeding the encoder another frame.
		void drain();
		// Whether packets are still to come: pump() has to be called again for them.
		bool busy() const
		{
			return m_encoding != 0 || m_draining;
		}
		void force_keyframe();
		bool output_changed() const noexcept
		{
			return m_output_changed;
		}
		// The parameter sets every file starts with; empty while the encoder names none.
		std::vector<u8> header() const;
	};
} // namespace pbd::clips
#endif
