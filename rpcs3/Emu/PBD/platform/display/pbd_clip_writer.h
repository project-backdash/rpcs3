#pragma once

// The MP4 file of a clip or a recording: its name, and the encoded packets written into it.
#include "Emu/PBD/core/display/pbd_clip_buffer.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"
#include "Emu/PBD/platform/display/pbd_clip_audio.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct AVFormatContext;

namespace pbd::clips
{
	struct options;

	// Packets carry their times in microseconds.
	inline constexpr AVRational microseconds{1, 1'000'000};

	// What became of a file once its writer finished.
	struct written_file
	{
		std::filesystem::path path; // empty when it held no picture and was removed
		bool complete = false;      // it plays, and a clip name shows it to the player
	};

	// A file destroyed before finish() is removed.
	struct mp4
	{
		AVFormatContext* format = nullptr;
		std::filesystem::path temporary, destination;
		std::int64_t start = -1;
		std::array<std::int64_t, 2> last{-1, -1};
		bool header = false, video = false;

		mp4(const std::filesystem::path& file, const display_shape::clip_size& size, const std::vector<std::uint8_t>& h264,
			const audio_track& track, std::int64_t from, bool recording);
		~mp4();
		mp4(const mp4&) = delete;
		mp4& operator=(const mp4&) = delete;
		void append(const packet_ptr& value);
		// Completes the file and gives it its name. A file with pictures in it is never removed: when it cannot be
		// completed or named, what was written stays in the folder.
		written_file finish(bool all_packets = true);

	private:
		bool claimed = false;
		// Writes the index and closes the file; false when a part of it did not reach the disk.
		bool close();
		void discard();
	};

	// Opens the next free file name in the player's clip folder.
	std::unique_ptr<mp4> open_file(const options& config, bool recording, const display_shape::clip_size& size,
		const std::vector<std::uint8_t>& h264, const audio_track& track, std::int64_t from);
} // namespace pbd::clips
