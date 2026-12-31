#pragma once

#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Shader builds the current draw waits for, shared with the liveness watch and freeze probe. A draw waiting on both its
// program and interpreter variant stalls ticks although nothing is stuck.
namespace pbd::shader_build
{
	// Once most base pipelines are available, remaining queued builds can finish during play.
	constexpr bool can_skip(std::uint32_t completed, std::uint32_t total)
	{
		return completed && completed < total && completed >= total - total / 4 - (total % 4 != 0);
	}

	enum class kind : std::uint32_t
	{
		none = 0,
		variant = 1, // the RSX thread builds an interpreter variant itself
		wait = 2,    // the RSX thread waits for a program building on another thread
	};

	struct facts
	{
		kind current = kind::none;
		std::uint64_t started_ns = 0; // steady clock; 0 while the RSX thread is not inside a build or wait
		std::uint64_t options = 0, state_hash = 0;
		std::uint32_t vertex_id = 0, fragment_id = 0; // the program pair the draw is waiting for
		std::uint32_t builds = 0;                     // builds and waits this process
		std::uint64_t longest_ns = 0, ended_ns = 0;   // ended_ns: steady clock end of the last one; 0 before the first
		std::uint32_t prebuild_queued = 0, prebuild_built = 0;
	};

	// Single writer (the RSX thread) for the build fields; any thread may read. The end stamp is stored before the start
	// is cleared, so a reader that sees no build in progress also sees the end of the one that just finished.
	class live
	{
		std::atomic<std::uint64_t> m_started{0}, m_options{0}, m_state{0}, m_longest{0}, m_ended{0};
		std::atomic<std::uint32_t> m_kind{0}, m_vertex{0}, m_fragment{0}, m_builds{0};
		std::atomic<std::uint32_t> m_prebuild_queued{0}, m_prebuild_built{0};
		std::atomic<bool> m_fight{false};

	public:
		void begin(kind what, std::uint64_t options, std::uint64_t state_hash, std::uint32_t vertex_id, std::uint32_t fragment_id, std::uint64_t now) noexcept;
		void end(std::uint64_t now) noexcept;

		void prebuild_queued(std::uint32_t count) noexcept
		{
			m_prebuild_queued.store(count, std::memory_order_relaxed);
		}

		void prebuilt() noexcept
		{
			m_prebuild_built.fetch_add(1, std::memory_order_relaxed);
		}

		// Set once the session publishes its first battle boundary; prebuilding stops there.
		void mark_fight() noexcept
		{
			m_fight.store(true, std::memory_order_relaxed);
		}

		bool fight_started() const noexcept
		{
			return m_fight.load(std::memory_order_relaxed);
		}

		facts read() const noexcept;
	};

	live& renderer() noexcept;

	// Marks the RSX thread inside a build or wait for its lifetime.
	class scope
	{
		live& m_state;

	public:
		scope(live& state, kind what, std::uint64_t options, std::uint64_t state_hash, std::uint32_t vertex_id = 0, std::uint32_t fragment_id = 0) noexcept
			: m_state(state)
		{
			m_state.begin(what, options, state_hash, vertex_id, fragment_id, steady_ns());
		}
		~scope()
		{
			m_state.end(steady_ns());
		}
		scope(const scope&) = delete;
		scope& operator=(const scope&) = delete;
	};

	std::string prebuild_text(const facts& value);

	// One line for the freeze probe and the stall stop.
	std::string describe(const facts& value, std::uint64_t now_ns);

	// A record names one interpreter variant a draw needed: compiler options and pipeline state. The renderer writes the
	// state bytes after this header; the name repeats the options and the state hash so a damaged file is skipped.
	struct record_header
	{
		std::uint32_t magic;
		std::uint32_t version;
		std::uint32_t vendor_id;
		std::uint32_t device_id;
		std::uint64_t options;
		std::uint32_t state_bytes;
		std::uint32_t reserved;
	};
	static_assert(sizeof(record_header) == 32);

	inline constexpr std::uint32_t record_magic = 0x49444250; // "PBDI"
	inline constexpr std::uint32_t record_version = 1;
	// Records built per process. Each costs one driver compile of the interpreter (0.1 s to about 6 s on the slowest
	// drivers seen), spread over boot, standby and the VS load; prebuilding stops when the fight begins.
	inline constexpr std::size_t prebuild_limit = 64;

	std::uint64_t hash_state(const void* state, std::size_t size) noexcept;
	std::string record_name(std::uint64_t options, std::uint64_t state_hash);
	bool record_valid(const std::string& name, const record_header& header, std::uint64_t file_bytes, std::uint32_t vendor_id,
		std::uint32_t device_id, const void* state, std::uint32_t state_bytes) noexcept;

	struct record_file
	{
		std::string name;
		std::int64_t mtime = 0;
		std::uint64_t bytes = 0;
	};

	// The newest records of the expected size, newest first (ties by name), each offered to accept() until limit are
	// accepted. accept() reads and validates one record and keeps it.
	template <typename Accept>
	std::size_t take_newest(std::vector<record_file> files, std::uint64_t record_bytes, std::size_t limit, Accept&& accept)
	{
		std::erase_if(files, [&](const record_file& file)
			{
				return file.bytes != record_bytes || file.name.size() != record_name(0, 0).size() || !file.name.ends_with(".bin");
			});
		std::sort(files.begin(), files.end(), [](const record_file& a, const record_file& b)
			{
				return a.mtime != b.mtime ? a.mtime > b.mtime : a.name < b.name;
			});
		std::size_t accepted = 0;
		for (const auto& file : files)
		{
			if (accepted >= limit)
				break;
			if (accept(file.name))
				++accepted;
		}
		return accepted;
	}
} // namespace pbd::shader_build
