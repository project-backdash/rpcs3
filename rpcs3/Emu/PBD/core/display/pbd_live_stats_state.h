#pragma once

// The netcode stats behind the connection line: relaxed atomics the owner thread writes and the RSX overlay reads. Each
// shown number is one atomic, so a torn read only mixes adjacent events for one refresh.
#include "Emu/PBD/core/util/pbd_env.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace pbd::live_stats
{
	// Text refresh period of the overlay: four refreshes a second.
	inline constexpr std::uint64_t refresh_interval_us = 250000;

	enum : std::uint32_t
	{
		mode_idle = 0,     // no session configured in this process (ordinary play)
		mode_straight = 1, // a session without rolling corrections or a peer (input script playback, single corrections)
		mode_rolling = 2,  // single-instance rolling corrections
		mode_peer = 3,     // two-peer fight from a start state
		mode_session = 4,  // netplay session (menus and matches) with a peer
		mode_practice = 5, // local Practice; the net line stays hidden but the shared leave prompt may show
	};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324) // The cache-line alignment and its tail padding are part of the published layout.
#endif
	struct alignas(64) block
	{
		std::atomic<std::uint32_t> generation{0}; // session configurations seen; 0 = no session in this process
#define PBD_LIVE_VALUE(type, name, initial) std::atomic<type> name{initial};
#include "Emu/PBD/core/display/pbd_live_stats_values.inc"
#undef PBD_LIVE_VALUE
	};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

	static_assert(std::atomic<std::uint32_t>::is_always_lock_free && std::atomic<std::int32_t>::is_always_lock_free &&
					  std::atomic<const char*>::is_always_lock_free,
		"the stats block must be lock-free");
	static_assert(alignof(block) == 64, "the stats block shares no cache line with the pacing atomics");

	inline block stats;

} // namespace pbd::live_stats
