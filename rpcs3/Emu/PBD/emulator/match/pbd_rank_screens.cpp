#include "stdafx.h"
#include "pbd_rank_screens.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/PBD/emulator/rollback/pbd_session_hooks.h"

#include <atomic>
#include <string_view>

LOG_CHANNEL(pbd_rank_log, "PBD Rank screens");

namespace pbd::rank_screens
{
	namespace
	{
		bool on = false;
		// The armed values and held ranks in one word, so the probes read one consistent set: the stakes in bytes 0 and 1, the
		// promoted ranks plus one (0 for none) in bytes 2 and 3, the held ranks in bytes 4 and 5.
		std::atomic<u64> packed{0};
		// Touched only by the probes, on the main thread.
		end_log match_ends;

		using guest_memory::read;

		// The two calls, the probe points after them and the phase-9 request after the second, as this executable holds them.
		bool pinned()
		{
			constexpr code_digest::site<5> pinned_code{{0x14274, after_battle_setup, 0x4353c, after_match_bookkeeping, 0x435fc},
				code_digest::parse("a095b919ea1b21ef8884404cc54f4ddc26e9338b9e6136b604fb99292887412b")};
			return pbd::guest_code::matches(pinned_code);
		}

		bool write(const pbd::rank_stakes::guest_write& at)
		{
			if (at.bytes == 1)
			{
				u8 byte = static_cast<u8>(at.value);
				return pbd::guest_memory::access(at.address, &byte, 1, true);
			}
			be_t<u32> word = at.value;
			return pbd::guest_memory::access(at.address, &word, sizeof(word), true);
		}

		u64 held_bytes(const std::array<u32, 2>& ranks) noexcept
		{
			return static_cast<u64>(pbd::game_profile::rank_byte(ranks[0])) << 32 | static_cast<u64>(pbd::game_profile::rank_byte(ranks[1])) << 40;
		}

		std::array<u32, 2> held_ranks(u64 word)
		{
			return {static_cast<u32>((word >> 32) & 0xff), static_cast<u32>((word >> 40) & 0xff)};
		}
	} // namespace

	void configure()
	{
		packed.store(0, std::memory_order_relaxed);
		match_ends.reset();
		const char* screens = pbd::configuration::current().find("PBD_RANK_SCREENS");
		on = screens && std::string_view(screens) == "1";
		if (on)
			pbd_rank_log.notice("Rank screens on: the stock stake marks and the rank-up screen follow the set's stakes.");
	}

	bool enabled() noexcept
	{
		return on;
	}

	void arm(const pbd::rank_stakes::game_values& values, const std::array<u32, 2>& held) noexcept
	{
		const auto rank = [](int value)
		{
			return static_cast<u64>(value < 0 ? 0 : (value + 1) & 0xff);
		};
		packed.store(static_cast<u64>(values.stake[0] & 0xff) | static_cast<u64>(values.stake[1] & 0xff) << 8 | rank(values.promote[0]) << 16 |
						 rank(values.promote[1]) << 24 | held_bytes(held),
			std::memory_order_release);
	}

	void hold(const std::array<u32, 2>& held) noexcept
	{
		packed.store((packed.load(std::memory_order_relaxed) & 0xffff'ffffull) | held_bytes(held), std::memory_order_release);
	}

	pbd::rank_stakes::game_values armed() noexcept
	{
		const u64 word = packed.load(std::memory_order_acquire);
		pbd::rank_stakes::game_values out;
		for (u32 side = 0; side < 2; ++side)
		{
			out.stake[side] = static_cast<u32>((word >> (8 * side)) & 0xff);
			out.promote[side] = static_cast<int>((word >> (16 + 8 * side)) & 0xff) - 1;
		}
		return out;
	}

	void event(ppu_thread& owner, u32 address) noexcept
	{
		if (!on || (address != after_battle_setup && address != after_match_bookkeeping) ||
			owner.id != pbd::supported_game::main_ppu_id || get_current_cpu_thread() != &owner || owner.gpr[2] != pbd::supported_game::toc ||
			!pbd::supported_executable::running())
			return;
		// VS only: the arcade modes keep the stock stakes and promotions.
		u32 mode = 0;
		if (!read(pbd::supported_game::game_mode_address, mode) || mode != pbd::supported_game::versus_mode)
			return;
		if (!pinned())
		{
			static std::atomic<bool> reported{false};
			if (!reported.exchange(true))
				pbd_rank_log.error("Rank screens: the code at the probe points differs from this executable's; nothing is written.");
			return;
		}
		const auto values = armed();
		pbd::rank_stakes::write_plan plan;
		std::optional<u32> winner;
		if (address == after_battle_setup)
		{
			plan = pbd::rank_stakes::stake_writes(values);
			match_ends.reset();
		}
		else
		{
			std::array<u8, 3> bytes{};
			if (pbd::guest_memory::access(pbd::game_profile::winner_bytes, bytes.data(), 3, false))
				winner = pbd::rank_stakes::winner_side(bytes);
			plan = pbd::rank_stakes::promotion_writes(values, winner, held_ranks(packed.load(std::memory_order_acquire)));
		}
		bool written = true;
		for (u32 i = 0; i < plan.count; ++i)
			written = write(plan.writes[i]) && written;
		static std::atomic<bool> setup_failed{false};
		if (!written && address == after_battle_setup && !setup_failed.exchange(true))
			pbd_rank_log.error("Rank screens: the stakes could not all be written; the game plays on with its own.");
		if (address == after_match_bookkeeping && plan.count && match_ends.due(winner, written))
			pbd_rank_log.notice("Rank screens: the match end names winner %s%s; %u write(s)%s.",
				winner ? (*winner ? "right" : "left") : "none", g_pbd_replay_frame.load(std::memory_order_relaxed) ? " (re-executed)" : "",
				plan.count, written ? "" : ", a write failed");
	}
} // namespace pbd::rank_screens
