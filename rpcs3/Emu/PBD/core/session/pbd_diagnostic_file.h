#pragma once

#include "Emu/PBD/core/session/pbd_diagnostic_budget.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace pbd::diagnostics
{
	// Teardown may request cancellation of a writer blocked in the host. Only Windows can cancel a write; elsewhere this does
	// nothing, and a caller must be able to leave the writer behind.
	void cancel_write(std::thread& writer) noexcept;

	struct launch_worker
	{
		template <typename Work>
		std::thread operator()(Work work) const
		{
			return std::thread(std::move(work));
		}
	};

	// Raw handles return short counts for ENOSPC and cancelled writes.
	class os_file
	{
#ifdef _WIN32
		void* handle = nullptr;
#else
		int descriptor = -1;
#endif
#ifdef PBD_DIAGNOSTIC_BUILD
		std::uint64_t fault_after = ~std::uint64_t{0}, written = 0;
#endif

	public:
		os_file() = default;
		os_file(const os_file&) = delete;
		os_file& operator=(const os_file&) = delete;
		~os_file();
		void close() noexcept;
		bool open(const std::string& path, bool replace = false);
		static bool clear_retained(const std::string& path) noexcept;
		std::uint64_t seek(std::uint64_t offset) noexcept;
		bool truncate() noexcept;
#ifdef _WIN32
		void* get_handle() const noexcept;
#else
		int get_handle() const noexcept;
#endif
		bool sync() noexcept;
		std::size_t write(const void* source, std::size_t size) noexcept;
	};

	template <typename Backend = os_file>
	class bounded_file
	{
		Backend output;
		std::string name, active;
		std::shared_ptr<budget> allowance;
		std::size_t group = 4;
		pool kind = pool::shared;
		std::uint64_t cap = 0, position = 0, segment_limit = 0;
		unsigned tail = 0;
		std::array<bool, 2> created{};
		// Only input steps count. Headers, rewind markers and the end record can rotate
		// a tail too, but never replace a missing step in the count.
		std::array<std::uint64_t, 2> tail_steps{};
		std::uint64_t retained = 0;
		bool good = false, failed = false, fixed = false, binary = false, marker_created = false, replace_existing = false;
		// A marker is part of the file's allowance, even if all data space is already occupied.
		static constexpr std::uint64_t marker_bytes = 128;
		void mark(std::string_view reason) noexcept
		{
			try
			{
				Backend marker;
				const auto path = name + ".stopped";
				const std::string text = std::string("output stopped: ") + std::string(reason) +
				                         ((created[0] || created[1]) ? "; newest_tail=" + std::to_string(tail ^ 1) : "") + "\n";
				if (allowance && allowance->grow(path, group, text.size(), kind) && marker.open(path, marker_created || replace_existing))
				{
					marker_created = true;
					marker.write(text.data(), text.size());
				}
			}
			catch (...)
			{
				// A stop marker that cannot be written is left out; the file it would have closed is already stopped.
			}
		}
		bool stop(const char* reason) noexcept
		{
			good = false;
			failed = true;
			mark(reason);
			output.close();
			return false;
		}
		bool piece(const char* bytes, std::size_t size)
		{
			const bool rotate = size > segment_limit || position > segment_limit - size;
			if (rotate)
			{
				if (fixed || binary)
					return stop("cap_reached");
				output.close();
				const auto selected = tail;
				active = name + ".tail." + std::to_string(selected);
				segment_limit = (cap - marker_bytes) / 4;
				if (size > segment_limit)
					return stop("row_exceeds_cap");
				if (!output.open(active, created[selected] || replace_existing))
					return stop("write_failed");
				// The second tail is new on its first use. Later wraps truncate only tails we created.
				retained -= std::exchange(tail_steps[selected], 0);
				position = 0;
			}
			if (!allowance->grow(active, group, position + size, kind))
				return stop("cap_reached");
			if (output.write(bytes, size) != size)
			{
				// A short append may already have left a prefix on disk. Restore the previous row boundary
				// while the handle still works. A failed rollback must still leave the stop marker.
				if (!fixed && !binary && output.seek(position) == position)
					output.truncate();
				return stop("write_failed");
			}
			position += size;
			if (rotate)
			{
				// Only a tail that accepted data can supersede the last successful one.
				created[tail] = true;
				tail ^= 1;
				mark("start_full");
			}
			return true;
		}

	public:
		// A new unreserved binary in the shared category, before other writers claim more bytes.
		static std::uint64_t binary_room(budget& run) noexcept
		{
			const auto cap = configured_limits()[4] / 4;
			return std::min(cap - marker_bytes, run.remaining(4));
		}
		bounded_file() = default;
		bounded_file(const bounded_file&) = delete;
		bounded_file& operator=(const bounded_file&) = delete;
		~bounded_file() = default;
		bool open(const std::string& path, bool replace = false, std::shared_ptr<budget> shared = {}, std::uint64_t limit = 0)
		{
			close();
			name = active = path;
			replace_existing = replace;
			const auto file = env::from_utf8(path);
			const auto filename = env::to_utf8(file.filename());
			allowance = shared ? std::move(shared) : run_budget(file.parent_path());
			group = category(filename);
			kind = group == 4 ? pool_of(filename) : pool::shared;
			fixed = kind == pool::health;
			binary = file.extension() == ".bin" || file.extension() == ".gz";
			const auto limits = configured_limits();
			cap = limit ? limit : group == 4 ? limits[group] / 4 :
			                                   limits[group];
			if (fixed)
				cap = 4096 + marker_bytes;
			// A file with its own share wraps or stops inside it.
			if (const auto own = allowance->reserve(kind); own && own < cap)
				cap = own;
			if (cap <= marker_bytes)
				return false;
			segment_limit = fixed || binary ? cap - marker_bytes : (cap - marker_bytes) / 2;
			position = 0;
			tail = 0;
			created = {};
			tail_steps = {};
			retained = 0;
			failed = marker_created = false;
			good = output.open(path, replace);
			if constexpr (requires { Backend::clear_retained(path); })
			{
				// Replacing a profile log starts a new capture. Old siblings must not masquerade as its end.
				if (good && replace && !Backend::clear_retained(path))
					return stop("retention_reset_failed");
			}
			if (!good)
				failed = true;
			return good;
		}
		explicit operator bool() const noexcept
		{
			return good;
		}
		bool stopped() const noexcept
		{
			return failed;
		}
		void close() noexcept
		{
			output.close();
			good = false;
		}
		// A fresh health pulse replaces the whole page. No part of a failed write needs to be retained.
		bool begin_snapshot()
		{
			if (!good && fixed && replace_existing && failed)
				open(name, true, allowance);
			return fixed && seek(0) == 0;
		}
		std::uint64_t seek(std::uint64_t offset) noexcept
		{
			if (!good || offset > segment_limit)
				return ~std::uint64_t{0};
			try
			{
				const auto result = output.seek(offset);
				if (result == offset)
					position = offset;
				else
					stop("write_failed");
				return result;
			}
			catch (...)
			{
				stop("write_failed");
				return ~std::uint64_t{0};
			}
		}
		auto get_handle() const noexcept
		{
			return output.get_handle();
		}
		bool sync() noexcept
		{
			if (!good)
				return false;
			if (!output.sync())
				return stop("write_failed");
			return true;
		}
		// Where a row's work starts, building it included: a failure costs that row alone.
		template <typename Build>
		bool write_row(Build&& build) noexcept
		{
			bool written = false;
			pbd::try_optional([&]
				{
					const auto text = build();
					written = write(text.data(), text.size()) == text.size();
				});
			return written;
		}
		std::uint64_t retained_steps() const noexcept
		{
			return retained;
		}
		bool write_step(std::string_view line) noexcept
		{
			if (line.empty() || write(line.data(), line.size()) != line.size())
				return false;
			++retained;
			if (created[0])
				++tail_steps[tail ^ 1];
			return true;
		}
		std::size_t write(const void* source, std::size_t size) noexcept
		{
			if (!good)
				return 0;
			try
			{
				const auto* bytes = static_cast<const char*>(source);
				if (fixed || binary)
					return piece(bytes, size) ? size : 0;
				std::size_t done = 0;
				while (done < size)
				{
					const auto rest = std::string_view(bytes + done, size - done);
					const auto room = segment_limit - position;
					auto count = rest.size();
					if (count > room)
					{
						const auto end = room ? rest.rfind('\n', static_cast<std::size_t>(room - 1)) : std::string_view::npos;
						const auto next = end == std::string_view::npos ? rest.find('\n') : end;
						count = next == std::string_view::npos ? rest.size() : next + 1;
					}
					if (!piece(bytes + done, count))
						return done;
					done += count;
				}
				return done;
			}
			catch (...)
			{
				stop("write_failed");
				return 0;
			}
		}
	};
	using file = bounded_file<>;

	// The first stall replaces any previous run's log. Later stalls share the open file and its retention budget.
	inline bool write_freeze(file& log, const std::filesystem::path& directory, std::string_view record)
	{
		if (!log && !log.stopped())
		{
			log.open(env::to_utf8(directory / "freeze-probe.txt"), true);
		}
		return log && log.write(record.data(), record.size()) == record.size();
	}
} // namespace pbd::diagnostics
