#include "stdafx.h"
#include "pbd_stage_rule_native.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include <atomic>

LOG_CHANNEL(pbd_stage_log, "PBD Stage rule");

namespace pbd::stage_rule
{
	namespace
	{
		std::atomic<u64> applied_generation{0};
	} // namespace

	bool applied(u64 generation) noexcept
	{
		return generation && applied_generation.load(std::memory_order_acquire) == generation;
	}

	bool apply(ppu_thread& owner, u64 generation) noexcept
	{
		try
		{
			if (applied(generation))
				return true;
			if (!generation || generation != static_cast<u64>(Emu.GetEmulationIdentifier()) ||
				owner.id != supported_game::main_ppu_id || get_current_cpu_thread() != &owner || owner.gpr[2] != supported_game::toc)
				return false;
			u8 value = 0;
			if (!vm::try_access(stage_list_byte, &value, 1, false))
				return false;
			const observation seen{pbd::hidden_selection::pinned_binary(), guest_memory::word(save_object_slot), guest_memory::word(stage_list_pointer),
				value};
			if (!open_stages(
					seen,
					[]
					{
						return vm::check_addr(stage_list_byte, vm::page_writable, 1);
					},
					[](u8 next)
					{
						vm::write8(stage_list_byte, next);
					}))
			{
				pbd_stage_log.error(
					"The stage list is not where it is expected: executable known %u, save slot 0x%x, pointer 0x%x", seen.pinned, seen.save_slot, seen.pointer);
				return false;
			}
			applied_generation.store(generation, std::memory_order_release);
			pbd_stage_log.notice("Original stages available: stage-list byte 0x%02x -> 0x%02x", value, *stage_list_value(seen));
			return true;
		}
		catch (...)
		{
			pbd_stage_log.error("Original stages could not be made available");
			return false;
		}
	}
} // namespace pbd::stage_rule
