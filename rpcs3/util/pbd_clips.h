#pragma once

#include "video_sink.h"
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace pbd::clips
{
	struct options
	{
		bool background = true;
		unsigned seconds = 30;
		unsigned sample_rate = 48000;
		unsigned channels = 2;
		std::string folder;
		// The mode and fighters after the date in a file name ("Ranked Fighter A vs Fighter B"); empty when not known.
		std::string label;
	};
	struct status
	{
		bool available = false;
		bool background = false;
		bool recording = false;
		// The last file written, and the last one that was a recording.
		std::string encoder, saved, recorded;
		// What is wrong now, and the last thing that went wrong: a clip saved right after a failed recording clears only the first.
		std::string error, last_error;
		// Counts the errors, so that the same one reported again is told again.
		std::uint64_t errors = 0;
		std::uint64_t dropped = 0;
	};

	class recorder final : public utils::video_sink
	{
		struct impl;
		std::shared_ptr<impl> m;
		std::thread worker;

	public:
		// The worker retains publish and its captures until any slow file close returns.
		recorder(options config, std::function<void(status)> publish);
		~recorder() override;
		void configure(options config);
		void save_clip();
		void toggle_recording();
		// Starts or stops, whatever happened since the player saw which of the two was offered.
		void set_recording(bool on);
		bool wants_frame() const override;
		bool asynchronous_capture() const override
		{
			return true;
		}
		bool needs_every_sample() const override
		{
			return true;
		}
		bool offer_frame(std::vector<u8>& frame, u32 pitch, u32 width, u32 height, s32 pixel_format, usz timestamp_ms) override;
		bool offer_samples(const u8* buf, u32 sample_count, u16 channels, usz timestamp_us) override;
		void frame_dropped() override;
		void readback_unavailable() override;
		void stop(bool flush = true) override;
		void pause(bool flush = true) override;
		void resume() override;
	};
	// Auxiliary pad buttons have no PS3 input bits. These requests do not touch the game's pad state.
	void request_save();
	void request_record();
	struct pad_requests
	{
		bool save = false, record = false;
	};
	pad_requests take_requests();
	// Whether the recorder can work here: it starts the video encoder the way the recorder does, and closes it again.
	bool hardware_available();
} // namespace pbd::clips
