// Modified by Project Backdash, 2026-12-10 to 2026-12-30.
#pragma once

#include "video_sink.h"

enum class recording_mode
{
	stopped = 0,
	rpcs3,
	cell
};

namespace utils
{
	class video_provider
	{
	public:
		video_provider() = default;
		~video_provider();

		bool set_video_sink(std::shared_ptr<video_sink> sink, recording_mode type);
		void set_pause_time_us(usz pause_time_us);

		void disable_async_capture();
		bool can_consume_frame();
		bool asynchronous_capture();
		void frame_dropped();
		void present_frame(std::vector<u8>&& data, u32 pitch, u32 width, u32 height, bool is_bgra, u64 capture_time_us = 0);

		void present_samples(const u8* buf, u32 sample_count, u16 channels, u64 capture_time_us = 0);

	private:
		recording_mode check_mode();

		recording_mode m_type = recording_mode::stopped;
		std::shared_ptr<video_sink> m_video_sink;
		shared_mutex m_video_mutex{};
		bool m_async_supported = true;
		shared_mutex m_audio_mutex{};
		atomic_t<bool> m_active{false};
		atomic_t<usz> m_start_time_us{umax};
		s64 m_last_video_pts_incoming = -1;
		s64 m_last_audio_pts_incoming = -1;
		usz m_pause_time_us = 0;
	};

} // namespace utils
