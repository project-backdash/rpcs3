#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pbd::atrac_failure
{
	inline constexpr std::uint32_t record_limit = 4;
	inline constexpr std::uint32_t max_packet_bytes = 0x2000;

	struct sample
	{
		std::uint32_t guest = 0, unit_length = 0, packet_length = 0, ats_bytes = 0;
		std::int32_t ffmpeg_error = 0;
		std::optional<std::uint32_t> ps3_error;
		std::optional<std::uint32_t> scene;
		std::uint32_t tick = 0, replay_pass = 0, rate = 0, channels = 0, ffmpeg_version = 0;
		std::string packet_hex;
	};

	inline std::string hex(std::span<const std::uint8_t> bytes)
	{
		return pbd::json::lower_hex(bytes);
	}

	inline const char* phase(std::optional<std::uint32_t> scene)
	{
		if (!scene)
			return "unknown";
		if (pbd::supported_game::battle_scene(*scene))
			return "fight";
		if (*scene == 1 || *scene == 2 || *scene == 8 || *scene == 12)
			return "load";
		return "other";
	}

	struct ticket
	{
		std::uint64_t generation = 0, command = 0;
		std::uint32_t ordinal = 0, handle = 0;
		std::optional<std::uint64_t> open_age_us;
	};

	inline std::string json(const ticket& t, const sample& s)
	{
		const auto number = [](auto v)
		{
			return v ? std::to_string(*v) : std::string("null");
		};
		return "{\"type\":\"atrac_failure\",\"schema\":2,\"record\":" + std::to_string(t.ordinal) +
		       ",\"limit\":" + std::to_string(record_limit) + ",\"generation\":" + std::to_string(t.generation) +
		       ",\"handle\":" + std::to_string(t.handle) + ",\"command\":" + std::to_string(t.command) +
		       ",\"open_age_us\":" + number(t.open_age_us) + ",\"guest\":" + std::to_string(s.guest) +
		       ",\"unit_length\":" + std::to_string(s.unit_length) + ",\"packet_length\":" + std::to_string(s.packet_length) +
		       ",\"ats_bytes\":" + std::to_string(s.ats_bytes) + ",\"ffmpeg_error\":" + std::to_string(s.ffmpeg_error) +
		       ",\"ps3_error\":" + number(s.ps3_error) + ",\"scene\":" + number(s.scene) +
		       ",\"phase\":\"" + phase(s.scene) + "\",\"tick\":" + std::to_string(s.tick) +
		       ",\"replay_pass\":" + std::to_string(s.replay_pass) +
		       ",\"last_correction_tick\":null,\"correction_end_age_us\":null,\"correction_context\":\"not_published\"" +
		       ",\"rate\":" + std::to_string(s.rate) + ",\"channels\":" + std::to_string(s.channels) +
		       ",\"ffmpeg_version\":" + std::to_string(s.ffmpeg_version) +
		       ",\"packet_complete\":" + (s.packet_hex.size() / 2 == s.packet_length ? "true" : "false") +
		       ",\"sample_time\":\"after_send_error\",\"packet_hex\":\"" + s.packet_hex + "\"}";
	}

	inline constexpr const char* file_name = "atrac-failure.jsonl";

	// Match configure_page_set: explicit probe pages use the probe output directory; player capture uses the tick trace's
	// parent. These are distinct session policies, and ordinary online games deliberately forbid a probe output override.
	inline std::filesystem::path run_folder(const std::filesystem::path& pages, const std::filesystem::path& output,
		const std::filesystem::path& trace)
	{
		if (!pages.empty())
			return pages.is_absolute() && output.is_absolute() ? output : std::filesystem::path{};
		return trace.is_absolute() ? trace.parent_path() : std::filesystem::path{};
	}

	// The run folder the launcher gave the session's other writers.
	inline std::filesystem::path run_folder()
	{
		return run_folder(pbd::configuration::current().path("PBD_TICK_PROBE_PAGES"), pbd::configuration::current().local_path("PBD_TICK_PROBE_OUTPUT"),
			pbd::configuration::current().local_path("PBD_TICK_TRACE"));
	}

	enum class write_result
	{
		skipped,
		written,
		failed
	};

	// Only a claimed rejection reaches this writer. Serialize complete JSON lines across decoders and close each append
	// before returning, so a later crash or log rotation cannot discard buffered failure records. A failed generation stays off.
	class file_writer
	{
		std::mutex mutex;
		std::uint64_t generation = 0;
		bool initialized = false, failed = false;

	public:
		write_result append(std::uint64_t current, const std::filesystem::path& folder, const std::string& line) noexcept
		{
			try
			{
				std::lock_guard lock(mutex);
				if (!initialized || generation != current)
				{
					initialized = true;
					generation = current;
					failed = false;
				}
				if (failed || folder.empty())
					return write_result::skipped;
				try
				{
					std::ofstream out(folder / file_name, std::ios::binary | std::ios::app);
					out.write(line.data(), static_cast<std::streamsize>(line.size()));
					out.put('\n');
					out.close();
					if (out)
						return write_result::written;
				}
				catch (...)
				{
					// A line that could not be written (allocation or file error) is reported as a failed write below.
				}
				failed = true;
				return write_result::failed;
			}
			catch (...)
			{
				return write_result::failed;
			}
		}
	};

	// Fixed host storage keeps timestamps out of guest state and savestates; missing opens give an unknown age, never
	// an invented one.
	class recorder
	{
		struct opened
		{
			std::uint32_t handle = 0;
			std::uint64_t time_us = 0, serial = 0;
		};
		struct rejected
		{
			std::uint32_t handle = 0;
			std::uint64_t command = 0, serial = 0;
		};
		std::mutex mutex;
		std::array<opened, 32> opens{};
		std::array<rejected, record_limit> failures{};
		std::uint64_t generation = 0, serial = 0;
		std::uint32_t count = 0;
		bool initialized = false;

		void select(std::uint64_t current)
		{
			if (!initialized || generation != current)
			{
				initialized = true;
				generation = current;
				opens = {};
				failures = {};
				count = 0;
				serial = 0;
			}
		}

	public:
		void open(std::uint64_t current, std::uint32_t handle, std::uint64_t now_us)
		{
			std::lock_guard lock(mutex);
			select(current);
			for (auto& item : opens)
				if (item.handle == handle)
				{
					item = {handle, now_us, ++serial};
					return;
				}
			for (auto& item : opens)
				if (!item.handle)
				{
					item = {handle, now_us, ++serial};
					return;
				}
		}

		void close(std::uint64_t current, std::uint32_t handle)
		{
			std::lock_guard lock(mutex);
			if (!initialized || generation != current)
				return;
			for (auto& item : opens)
				if (item.handle == handle)
					item = {};
		}

		std::optional<ticket> claim(std::uint64_t current, std::uint32_t handle, std::uint64_t command, std::uint64_t now_us)
		{
			std::lock_guard lock(mutex);
			select(current);
			if (count == record_limit)
				return std::nullopt;
			std::uint64_t open_serial = 0;
			std::optional<std::uint64_t> age;
			for (const auto& item : opens)
				if (item.handle == handle)
				{
					open_serial = item.serial;
					if (now_us >= item.time_us)
						age = now_us - item.time_us;
					break;
				}
			for (std::uint32_t i = 0; i < count; ++i)
				if (failures[i].handle == handle && failures[i].command == command && failures[i].serial == open_serial)
					return std::nullopt;
			failures[count++] = {handle, command, open_serial};
			return ticket{current, command, count, handle, age};
		}

		// Reserve before observing: exhausted/duplicate errors do no reads, formatting or I/O. The reservation survives a
		// failed sink, so diagnostics never retry a rejected command or turn an allocation failure into a decoder failure.
		template <typename Observe, typename Sink>
		void record(std::uint64_t current, std::uint32_t handle, std::uint64_t command, std::uint64_t now_us,
			Observe&& observe, Sink&& sink) noexcept
		{
			try
			{
				if (const auto t = claim(current, handle, command, now_us))
					sink(json(*t, observe()));
			}
			catch (...)
			{
				// Diagnostics never throw into the decoder's thread; the reservation above keeps the command from being retried.
			}
		}
	};
} // namespace pbd::atrac_failure
