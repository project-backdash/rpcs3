#pragma once

// The rate the host runs the game at. A load, a replay's speed or fast forward and a watcher's catch-up run it at another
// rate for a while; the player's own rate is kept once, in the boot's pacing channel, and comes back from there.

#include "Emu/system_config.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"

namespace pbd::host_pace
{
	inline u32 current() noexcept
	{
		return static_cast<u32>(g_cfg.video.vblank_rate.get());
	}

	// The player's own rate, whatever the game runs at now.
	inline u32 player(const replay_pacing::channel& pacing) noexcept
	{
		const u32 kept = pacing.player_vblank.load(std::memory_order_acquire);
		return kept ? kept : current();
	}

	// Only the pacing owner may change the rate. Saving the player's rate and updating the live and published rates form one transition.
	inline void run_at(replay_pacing::channel& pacing, u32 rate) noexcept
	{
		const u32 own = player(pacing);
		pacing.player_vblank.store(rate == own ? 0 : own, std::memory_order_release);
		g_cfg.video.vblank_rate.set(rate);
		pacing.vblank_request.store(rate, std::memory_order_release);
	}

	inline void put_back(replay_pacing::channel& pacing) noexcept
	{
		if (const u32 own = pacing.player_vblank.load(std::memory_order_acquire))
			run_at(pacing, own);
	}
} // namespace pbd::host_pace
