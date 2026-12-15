#include "stdafx.h"
#include "pbd_fight_money_native.h"
#include "Emu/PBD/core/customs/pbd_fight_money.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/emulator/game/pbd_native_call.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/System.h"

LOG_CHANNEL(pbd_money_log, "PBD Fight money");

namespace pbd::fight_money
{
	bool boundary(ppu_thread& owner, std::uint32_t address) noexcept
	{
		if (address != supported_game::boundary_pc || owner.id != supported_game::main_ppu_id || practice::native::in_native_call() ||
			Emu.GetTitleID() != supported_game::title_id || Emu.GetExecutableHash() != supported_game::executable_hash)
			return true;
		try
		{
			static thread_local u64 granted_generation = 0;
			const auto generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			const bool granted = generation && granted_generation == generation;
			// The costume editor's shop spends its card's balance, which never passes the select confirm, so every
			// boundary restores the maximum while the editor runs.
			if (granted && !session_mode::customize())
				return true;
			const auto word = [](u32 address)
			{
				be_t<u32> value{};
				return vm::try_access(address, &value, sizeof(value), false) ? u32{value} : ~0u;
			};
			// Earlier boot frames can still replace the save from disk. Both setup recipes and all restored player starts
			// reach select 3/44 (VS mode 4, Practice mode 10), after that load and before any stock shop reads the balance.
			const auto mode = word(supported_game::game_mode_address);
			if ((mode != 4 && mode != 10) || word(supported_game::scene_address) != 3 || word(supported_game::subscene_address) != 44)
				return true;
			if (!generation || get_current_cpu_thread() != &owner || owner.gpr[2] != supported_game::toc)
				return false;
			const auto read = [](u32 address, std::span<u8> bytes)
			{
				return vm::try_access(address, bytes.data(), bytes.size(), false);
			};
			const auto write = [](u32 address, std::span<const u8> bytes)
			{
				return vm::try_access(address, const_cast<u8*>(bytes.data()), bytes.size(), true);
			};
			const auto result = maximise(granted || hidden_selection::pinned_binary(), read, [](u32 address, u32 bytes)
				{
					return vm::check_addr(address, vm::page_writable, bytes);
				},
				write);
			if (result.state != status::applied)
			{
				pbd_money_log.error("Fight money grant refused: unexpected or unreadable initialized save.");
				return false;
			}
			granted_generation = generation;
			if (!granted || result.writes)
				pbd_money_log.notice("Fight money maximum: %u; profiles %u; words changed %u.", maximum, result.profiles, result.writes);
			if (session_mode::customize())
			{
				// The editor's card is the left player's (pbd_custom_editor.cpp writes its look into that card).
				u32 card_writes = 0;
				if (!fill_card(0, read, write, card_writes))
				{
					pbd_money_log.error("Fight money grant refused: the editor's card balance cannot be read or written.");
					return false;
				}
				if (card_writes)
					pbd_money_log.notice("Fight money maximum on the editor's card.");
			}
			return true;
		}
		catch (...)
		{
			pbd_money_log.error("Fight money grant failed.");
			return false;
		}
	}
} // namespace pbd::fight_money
