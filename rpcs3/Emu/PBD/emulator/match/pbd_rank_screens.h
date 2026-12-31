#pragma once

#include "Emu/PBD/core/match/pbd_rank_stakes.h"

#include <array>
#include <cstdint>
#include <optional>

class ppu_thread;

// PBD_RANK_SCREENS=1 enables the game's stake banners and promotion screen in VS games.
namespace pbd::rank_screens
{
	using u32 = std::uint32_t;

	// The probe points: after the battle-setup call returns (on every battle init), and after the end-of-match
	// bookkeeping call returns, before the game requests its next phase.
	inline constexpr u32 after_battle_setup = 0x14278, after_match_bookkeeping = 0x43540;

	// Reads the switch for this run of the game.
	void configure();
	bool enabled() noexcept;

	// Players arm agreed values when applying a game command; viewers arm recorded values at values_may_change boundaries.
	// `held` contains the ranks currently written by the profile writer.
	void arm(const pbd::rank_stakes::game_values& values, const std::array<u32, 2>& held) noexcept;
	// A fighter changed in the select brings another rank: the probes put back the one shown now.
	void hold(const std::array<u32, 2>& held) noexcept;
	// The values the probes write.
	pbd::rank_stakes::game_values armed() noexcept;

	// The end-of-match probe runs every frame at each round end. Log changes of winner or write outcome, suppressing
	// winnerless successful writes.
	class end_log
	{
	public:
		void reset() noexcept
		{
			logged = 0;
		}
		bool due(std::optional<u32> winner, bool written) noexcept
		{
			const u32 outcome = (winner && *winner < 2 ? *winner + 1 : 0) | (written ? 0 : 4);
			if (!outcome || outcome == logged)
				return false;
			logged = outcome;
			return true;
		}

	private:
		u32 logged = 0; // the winner plus one (0 for none), and 4 when a write failed
	};

	// The probe at either site, on the main thread, in a fresh or a re-executed frame alike: the stock resets run there
	// too, so its writes are made again wherever the stock writes are.
	void event(ppu_thread& owner, u32 address) noexcept;
} // namespace pbd::rank_screens
