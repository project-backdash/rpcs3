#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pbd::clips
{
	template <typename Exists>
	std::optional<std::string> available_filename(const std::string& base, Exists exists)
	{
		for (unsigned copy = 1; copy < 1000; ++copy)
		{
			auto name = base + (copy == 1 ? "" : " (" + std::to_string(copy) + ")") + ".mp4";
			if (!exists(name) && !exists(name + ".part"))
				return name;
		}
		return {};
	}
	struct packet
	{
		std::vector<std::uint8_t> bytes;
		std::int64_t time_us = 0;
		std::int64_t duration_us = 0;
		bool audio = false;
		bool keyframe = false;
	};
	using packet_ptr = std::shared_ptr<const packet>;

	// A recording starts on the first video keyframe. The recent clip buffer has an independent lifetime.
	template <class File>
	class live_recording
	{
		bool requested = false;
		std::unique_ptr<File> file;

	public:
		void start() noexcept
		{
			requested = true;
		}
		bool active() const noexcept
		{
			return requested;
		}
		std::unique_ptr<File> stop() noexcept
		{
			requested = false;
			return std::move(file);
		}
		// Publish the status when a file opens or a recording fails. `failed` takes the file with what was written before the
		// failure, or none when it could not be opened.
		template <class Open, class Failed>
		bool append(const packet_ptr& value, Open open, Failed failed)
		{
			if (!requested)
				return false;
			const bool opening = !file;
			if (opening && (value->audio || !value->keyframe))
				return false;
			try
			{
				if (opening)
					file = open(value->time_us);
				file->append(value);
				return opening;
			}
			catch (...)
			{
				failed(stop());
				return true;
			}
		}
	};

	// Owned by the encoder thread. Saving shares encoded bytes; it never encodes them again.
	class buffer
	{
		std::deque<packet_ptr> m_packets;
		std::size_t m_bytes = 0;
		std::int64_t m_span_us = 30'000'000;
		static constexpr std::size_t byte_limit = 384 * 1024 * 1024;

	public:
		void clear();
		void seconds(unsigned value)
		{
			m_span_us = std::clamp(value, 15u, 300u) * 1'000'000ll;
		}
		std::size_t bytes() const
		{
			return m_bytes;
		}
		void push(packet_ptr value);
		std::vector<packet_ptr> snapshot() const;
	};

	// The clip file name's label: ASCII letters, digits, hyphens and dots kept, anything else one space, no leading
	// dot, no trailing space or dot, at most 80 characters, because the text arrives through a file.
	std::string file_label(std::string_view text);
} // namespace pbd::clips
