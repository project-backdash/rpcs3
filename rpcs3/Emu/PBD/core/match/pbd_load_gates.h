#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"

#include <algorithm>
#include <cstdint>

namespace pbd::rematch
{
	// Count only ticks spent on the gated screens, once per load. The game's boundary passes
	// before its screen handler runs, so the interval just finished belongs to the previous scene.
	class load_gates
	{
		using u32 = std::uint32_t;
		u32 previous = 0, last = 0;
		u32 init = 0, vs = 0, battle = 0;

	public:
		u32 observe(u32 boundary, u32 scene, bool straight_to_vs)
		{
			// Each gate has its own wall clock. Repeated visits cannot keep adding time to the frame guard.
			constexpr auto maximum = static_cast<u32>(60 * (peer_recovery::exit_gate.load_us / 1'000'000));
			const auto count = [&](u32& ticks)
			{
				if (boundary > last)
					ticks += std::min(boundary - last, maximum - ticks);
			};
			if (previous == supported_game::scene::mode_init && straight_to_vs)
				count(init);
			if (previous == supported_game::scene::pre_vs_load)
				count(vs);
			if (previous == supported_game::scene::pre_battle_load)
				count(battle);
			previous = scene;
			last = boundary;
			return init + vs + battle;
		}
	};
} // namespace pbd::rematch
