#pragma once
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_types.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <span>
#include <vector>

// Owner-thread timeline for diagnostic builds (PBD_OWNER_TIMELINE=1) on fn-probe.csv's clock; player builds compile the
// calls to nothing.
namespace pbd::owner_timeline
{
	struct entry
	{
		u32 kind;
		u32 a;
		u64 ns; // steady_clock, ns since its epoch (fn-probe-summary.json carries origin_steady_ns for alignment)
		u64 b;
		u64 c; // zero for command-buffer wait records
	};

	inline u64 now_ns()
	{
		return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}

	// The calling thread's host cycles (QueryThreadCycleTime), or zero outside Windows; defined in pbd_write_watch.cpp.
	u64 thread_cycles();

#ifdef PBD_DIAGNOSTIC_BUILD
	inline bool read_enabled()
	{
		const char* v = pbd::configuration::current().find("PBD_OWNER_TIMELINE");
		return v && v[0] == '1';
	}

	inline const bool enabled = read_enabled();

	// The owner PPU and its write-fault handler record; the report reads the rows after the run.
	struct recording
	{
		std::vector<entry> ring = std::vector<entry>(enabled ? 4'000'000 : 0);
		std::atomic<u64> used{0};
		std::atomic<u64> dropped{0};
	};
	namespace detail
	{
		inline recording timeline;
	}

	inline void record(u32 kind, u32 a, u64 b, u64 c = 0)
	{
		auto& t = detail::timeline;
		const u64 i = t.used.fetch_add(1, std::memory_order_relaxed);
		if (i >= t.ring.size())
		{
			t.dropped.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		t.ring[i] = entry{kind, a, now_ns(), b, c};
	}
	inline u64 recorded() noexcept
	{
		return detail::timeline.used.load();
	}
	inline u64 dropped() noexcept
	{
		return detail::timeline.dropped.load();
	}
	// The rows recorded so far, up to the ring's size.
	inline std::span<const entry> rows() noexcept
	{
		return std::span<const entry>(detail::timeline.ring).first(std::min<u64>(recorded(), detail::timeline.ring.size()));
	}
#else
	inline constexpr bool enabled = false;
	inline void record(u32, u32, u64, u64 = 0) noexcept
	{
	}
	inline u64 recorded() noexcept
	{
		return 0;
	}
	inline u64 dropped() noexcept
	{
		return 0;
	}
#endif

	constexpr u32 owner_id = pbd::supported_game::main_ppu_id;
} // namespace pbd::owner_timeline
