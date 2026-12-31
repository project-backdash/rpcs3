#include "stdafx.h"
#include "Emu/PBD/platform/display/pbd_clip_writer.h"
#include "Emu/PBD/platform/display/pbd_clip_checks.h"
#include "Emu/PBD/platform/display/pbd_clip_colours.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Utilities/File.h"
#include "util/pbd_clips.h"

#include <algorithm>
#include <ctime>
#include <mutex>
#include <stdexcept>
#include <system_error>

extern "C"
{
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
}

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#endif

namespace pbd::clips
{
	namespace
	{
		std::mutex output_name_mutex;

		std::filesystem::path folder(const std::string& configured)
		{
			if (!configured.empty())
				return pbd::env::from_utf8(configured);
#ifdef _WIN32
			PWSTR path = nullptr;
			require(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &path)) && path);
			std::filesystem::path result(path);
			CoTaskMemFree(path);
			return result / "Project Backdash";
#else
			throw std::runtime_error("Choose a folder for recordings.");
#endif
		}

		// "Project Backdash 2026-01-01 14-17-22 Ranked Fighter A vs Fighter B.mp4" in the player's own time ("... Recording ..."
		// for a recording). The date comes first, so the folder sorts by when the moment happened; the mode and fighters
		// follow when the launcher knows them. A second file with the same name gets " (2)", " (3)" and so on.
		std::filesystem::path filename(const options& config, bool recording)
		{
			const auto now = std::time(nullptr);
			std::tm time{};
#ifdef _WIN32
			localtime_s(&time, &now);
#else
			localtime_r(&now, &time);
#endif
			char stamp[32]{};
			std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", &time);
			const auto label = file_label(config.label);
			const auto base = std::string(recording ? "Project Backdash Recording " : "Project Backdash ") + stamp + (label.empty() ? "" : " " + label);
			const auto directory = folder(config.folder);
			const auto name = available_filename(base, [&](const std::string& file)
				{
					return std::filesystem::exists(directory / file);
				});
			require(name.has_value());
			return directory / *name;
		}
	} // namespace

	mp4::mp4(const std::filesystem::path& file, const display_shape::clip_size& size, const std::vector<std::uint8_t>& h264,
		const audio_track& track, std::int64_t from, bool recording)
		: temporary(file), destination(file), start(from)
	{
		temporary += ".part";
		try
		{
			require(!h264.empty());
			std::filesystem::create_directories(file.parent_path());
			check_codec(avformat_alloc_output_context2(&format, nullptr, "mp4", env::to_utf8(temporary).c_str()));
			require(format);
			auto* stream = avformat_new_stream(format, nullptr);
			require(stream);
			stream->time_base = microseconds;
			stream->avg_frame_rate = {60, 1};
			auto* codec = stream->codecpar;
			codec->codec_type = AVMEDIA_TYPE_VIDEO;
			codec->codec_id = AV_CODEC_ID_H264;
			codec->width = size.width;
			codec->height = size.height;
			name_clip_colours(*codec);
			codec->extradata = static_cast<std::uint8_t*>(av_mallocz(h264.size() + AV_INPUT_BUFFER_PADDING_SIZE));
			require(codec->extradata);
			std::copy(h264.begin(), h264.end(), codec->extradata);
			codec->extradata_size = static_cast<int>(h264.size());
			if (track)
			{
				auto* sound = avformat_new_stream(format, nullptr);
				require(sound);
				sound->time_base = microseconds;
				require(track.copy_to(*sound->codecpar));
			}
			// FFmpeg truncates on open. Claim the name first, including against other recorder processes.
			const auto path = env::to_utf8(temporary);
			fs::file claim(path, fs::write_new + fs::isfile);
			require(static_cast<bool>(claim));
			claimed = true;
			claim.close();
			check_codec(avio_open(&format->pb, path.c_str(), AVIO_FLAG_WRITE));
			AVDictionary* flags = nullptr;
			// Moving the index to the front rewrites all the media at close. Only short clips have a bounded size.
			if (!recording)
				av_dict_set(&flags, "movflags", "+faststart", 0);
			const auto result = avformat_write_header(format, &flags);
			av_dict_free(&flags);
			check_codec(result);
			header = true;
		}
		catch (...)
		{
			discard();
			throw;
		}
	}

	mp4::~mp4()
	{
		discard();
	}

	void mp4::append(const packet_ptr& value)
	{
		if (value->time_us < start || (value->audio && format->nb_streams < 2))
			return;
		const unsigned index = value->audio ? 1 : 0;
		auto* stream = format->streams[index];
		const auto pts = av_rescale_q(value->time_us - start, microseconds, stream->time_base);
		if (pts <= last[index])
			return;
		AVPacket* packet = av_packet_alloc();
		require(packet);
		const int allocated = av_new_packet(packet, static_cast<int>(value->bytes.size()));
		if (allocated < 0)
		{
			av_packet_free(&packet);
			check_codec(allocated);
		}
		std::copy(value->bytes.begin(), value->bytes.end(), packet->data);
		packet->pts = packet->dts = pts;
		packet->duration = av_rescale_q(value->duration_us, microseconds, stream->time_base);
		packet->stream_index = index;
		if (value->keyframe)
			packet->flags |= AV_PKT_FLAG_KEY;
		const auto result = av_interleaved_write_frame(format, packet);
		av_packet_free(&packet);
		check_codec(result);
		last[index] = pts;
		video |= !value->audio;
	}

	bool mp4::close()
	{
		bool ok = header;
		if (header && av_write_trailer(format) < 0)
			ok = false;
		if (format->pb && avio_closep(&format->pb) < 0)
			ok = false;
		avformat_free_context(format);
		format = nullptr;
		return ok;
	}

	void mp4::discard()
	{
		if (!format)
			return;
		close();
		if (!claimed)
			return;
		std::error_code error;
		std::filesystem::remove(temporary, error);
	}

	written_file mp4::finish(bool all_packets)
	{
		if (!video)
		{
			discard();
			return {};
		}
		if (!format)
			return {};
		const bool complete = close() && all_packets;
		// The destination could have been taken during the recording, or even while picking a fallback.
		const auto source = env::to_utf8(temporary);
		if (complete && fs::rename(source, env::to_utf8(destination), false))
			return {destination, true};
		std::error_code error;
		const auto directory = destination.parent_path();
		const auto name = available_filename(env::to_utf8(destination.stem()) + (complete ? "" : " (unfinished)"), [&](const std::string& file)
			{
				return std::filesystem::exists(directory / file, error);
			});
		if (name && fs::rename(source, env::to_utf8(directory / *name), false))
			return {directory / *name, complete};
		return {temporary, false};
	}

	std::unique_ptr<mp4> open_file(const options& config, bool recording, const display_shape::clip_size& size,
		const std::vector<std::uint8_t>& h264, const audio_track& track, std::int64_t from)
	{
		// Both output threads hold the lock through MP4 creation. Active .part files reserve their names.
		std::lock_guard lock(output_name_mutex);
		return std::make_unique<mp4>(filename(config, recording), size, h264, track, from, recording);
	}
} // namespace pbd::clips
