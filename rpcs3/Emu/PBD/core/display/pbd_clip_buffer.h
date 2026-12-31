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
		std::int64_t since_us = 0;
		std::unique_ptr<File> file;

	public:
		void start(std::int64_t first_us = 0) noexcept
		{
			since_us = first_us;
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
		// Keep accepting packets until the last picture arrives or the encoder runs out of time. A failed
		// append already closed the file. Otherwise even a missing first keyframe needs a result.
		template <class Pump, class MoreTime, class End>
		void finish(Pump pump, MoreTime more_time, End end)
		{
			bool complete = false;
			while (active())
			{
				complete = pump();
				if (complete || !active() || !more_time())
					break;
			}
			if (active())
				end(stop(), complete);
		}
		// Publish the status when a file opens or a recording fails. `failed` takes the file with what was written before the
		// failure, or none when it could not be opened.
		template <class Open, class Failed>
		bool append(const packet_ptr& value, Open open, Failed failed)
		{
			if (!requested)
				return false;
			const bool opening = !file;
			if (opening && (value->audio || !value->keyframe || value->time_us < since_us))
				return false;
			try
			{
				if (opening)
					file = open(value->time_us);
				if (file)
				{
					file->append(value);
					return opening;
				}
			}
			catch (...)
			{
				// A thrown error and a null opener both hand the recording back below.
			}
			failed(stop());
			return true;
		}
	};

	// A missing file turns background capture off, and the same settings count as new once it is back.
	class settings_file
	{
		std::optional<std::string> previous;
		bool unreadable = false;

	public:
		bool changed(std::optional<std::string> bytes, bool present = false)
		{
			// One incomplete read can coincide with the launcher rewriting its label.
			const bool failed = !bytes && present;
			if (!std::exchange(unreadable, failed) && failed)
				return false;
			if (previous == bytes)
				return false;
			previous = std::move(bytes);
			return true;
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
		// Video packets arrive in encoder timestamp order. Audio may interleave out of order.
		void push(packet_ptr value);
		std::vector<packet_ptr> snapshot() const;
	};

	// The clip file name's label: ASCII letters, digits, hyphens and dots kept, anything else one space, no leading
	// dot, no trailing space or dot, at most 80 characters, because the text arrives through a file.
	std::string file_label(std::string_view text);
} // namespace pbd::clips
