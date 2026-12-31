#include "stdafx.h"
#include "pbd_fight_money_native.h"
#include "Emu/PBD/core/customs/pbd_fight_money.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/System.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"

LOG_CHANNEL(pbd_balance_log, "PBD Profile balance");

namespace pbd::fight_money
{
	void boundary(ppu_thread& owner, std::uint32_t address) noexcept
	{
		if (address != supported_game::boundary_pc || owner.id != supported_game::main_ppu_id || practice::native::in_native_call() ||
			!supported_executable::running())
			return;
		static thread_local u64 checked_generation = 0, left_generation = 0;
		u64 generation = 0;
		try
		{
			generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			if (generation && left_generation == generation)
				return;
			const bool checked = generation && checked_generation == generation;
			// The costume editor's shop changes its card's balance word, which never passes the select confirm, so every
			// boundary checks the words again while the editor runs.
			if (checked && !session_mode::customize())
				return;
			// Earlier boot frames can still replace the save from disk. Both setup recipes and all restored player starts
			// reach the character select with nothing pending, after that load and before any stock
			// shop reads the balance.
			const auto mode = guest_memory::word(supported_game::game_mode_address);
			if ((mode != supported_game::versus_mode && mode != supported_game::practice_mode) ||
				guest_memory::word(supported_game::scene_address) != supported_game::scene::character_select ||
				guest_memory::word(supported_game::subscene_address) != supported_game::scene::nothing_pending)
				return;
			if (!generation || get_current_cpu_thread() != &owner || owner.gpr[2] != supported_game::toc)
				return;
			const auto read = [](u32 address, std::span<u8> bytes)
			{
				return pbd::guest_memory::access(address, bytes.data(), bytes.size(), false);
			};
			const auto write = [](u32 address, std::span<const u8> bytes)
			{
				return pbd::guest_memory::access(address, const_cast<u8*>(bytes.data()), bytes.size(), true);
			};
			const auto result = write_balances(checked || hidden_selection::pinned_binary(), read, [](u32 address, u32 bytes)
				{
					return vm::check_addr(address, vm::page_writable, bytes);
				},
				write);
			if (!settled(result.state))
				return;
			if (result.state != status::applied)
			{
				left_generation = generation;
				pbd_balance_log.error("Profile balance update refused. Words without verified restoration: %u.", result.writes);
				return;
			}
			checked_generation = generation;
			if (!checked || result.writes)
				pbd_balance_log.notice("Profile balance words hold %u; profiles %u; words changed %u.", balance_limit, result.profiles, result.writes);
			if (session_mode::customize())
			{
				// The editor's card is the left player's (pbd_custom_editor.cpp writes its look into that card).
				u32 card_writes = 0;
				if (!write_card(0, read, write, card_writes))
				{
					left_generation = generation;
					pbd_balance_log.error("Profile balance words not written: the editor's card cannot be read or written.");
					return;
				}
				if (card_writes)
					pbd_balance_log.notice("Profile balance word changed on the editor's card.");
			}
		}
		catch (...)
		{
			left_generation = generation;
			pbd_balance_log.error("Profile balance words not written: the check failed.");
		}
	}
} // namespace pbd::fight_money
