#pragma once

#include "Emu/PBD/core/session/pbd_mismatch_transition.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace pbd::loader_observation
{
	// At these two instructions r3 already contains the value the game will use.
	inline constexpr std::uint32_t reader_result = 0x9a888, decoder_result = 0x1ebe28;

	// The owner PPU runs the return probes and consumes their results at the following boundary.
	inline thread_local mismatch_bundle::poll_results pending;
	inline thread_local std::uint32_t next_boundary = UINT32_MAX;

	// Both guest workers return to the same wait after handling work. Keep only the
	// semaphore identity and tick of re-entry. The first wait is not a completion.
	struct observation
	{
		std::atomic<std::uint64_t> generation{UINT64_MAX};
		std::atomic<std::uint64_t> last{0};

		void wait(std::uint64_t epoch, std::uint32_t id, std::uint32_t tick)
		{
			if (generation.load(std::memory_order_relaxed) != epoch || last.load(std::memory_order_relaxed) >> 32 != id)
				tick = UINT32_MAX;
			last.store((std::uint64_t{id} << 32) | tick, std::memory_order_release);
			generation.store(epoch, std::memory_order_release);
		}
	};

	inline std::array<observation, 2> workers{};
} // namespace pbd::loader_observation
