#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <memory>
#include <utility>
#include <mutex>
#include <optional>
#include <span>
#include <string>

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

	std::string hex(std::span<const std::uint8_t> bytes);

	const char* phase(std::optional<std::uint32_t> scene);

	struct ticket
	{
		std::uint64_t generation = 0, command = 0;
		std::uint32_t ordinal = 0, handle = 0;
		std::optional<std::uint64_t> open_age_us;
	};

	std::string json(const ticket& t, const sample& s);

	inline constexpr const char* file_name = "atrac-failure.jsonl";

	// Match configure_page_set: explicit probe pages use the probe output directory; player capture uses the tick trace's
	// parent. These are distinct session policies, and ordinary online games deliberately forbid a probe output override.
	std::filesystem::path run_folder(const std::filesystem::path& pages, const std::filesystem::path& output,
		const std::filesystem::path& trace);

	// The run folder the launcher gave the session's other writers.
	std::filesystem::path run_folder();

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
		write_result append(std::uint64_t current, const std::filesystem::path& folder, const std::string& line) noexcept;
	};

	// The decoder never owns the file lock. At most one drain and a bounded set of owned lines can outlive it.
	class queued_writer
	{
		struct row
		{
			std::uint64_t generation;
			std::filesystem::path folder;
			std::string line;
		};
		struct state
		{
			std::mutex mutex;
			std::deque<row> rows;
			bool active = false;
			file_writer file;

			void drain()
			{
				std::unique_lock lock(mutex);
				while (!rows.empty())
				{
					auto next = std::move(rows.front());
					rows.pop_front();
					lock.unlock();
					if (file.append(next.generation, next.folder, next.line) == write_result::failed)
						std::fputs("Could not append atrac-failure.jsonl in the run folder; file recording is disabled for this generation.\n", stderr);
					lock.lock();
				}
				active = false;
			}
		};
		std::shared_ptr<state> data = std::make_shared<state>();

	public:
		template <typename Launch>
		bool offer(std::uint64_t generation, std::filesystem::path folder, std::string line, Launch launch)
		{
			std::lock_guard lock(data->mutex);
			if (data->rows.size() >= record_limit)
				return false;
			data->rows.push_back({generation, std::move(folder), std::move(line)});
			if (!data->active)
			{
				try
				{
					launch([owner = data]
						{
							owner->drain();
						});
					data->active = true;
				}
				catch (...)
				{
					data->rows.pop_back();
					return false;
				}
			}
			return true;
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

		void select(std::uint64_t current);

	public:
		void open(std::uint64_t current, std::uint32_t handle, std::uint64_t now_us) noexcept;

		void close(std::uint64_t current, std::uint32_t handle) noexcept;

		std::optional<ticket> claim(std::uint64_t current, std::uint32_t handle, std::uint64_t command, std::uint64_t now_us);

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
