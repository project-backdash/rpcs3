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

	const char* apply(ppu_thread& owner, u64 generation) noexcept
	{
		try
		{
			if (applied(generation))
				return nullptr;
			if (!generation || generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
				return "the emulation generation is not current";
			if (owner.id != supported_game::main_ppu_id || get_current_cpu_thread() != &owner)
				return "the main PPU thread is not current";
			if (owner.gpr[2] != supported_game::toc)
				return "the main PPU table of contents differs";
			u8 value = 0;
			if (!pbd::guest_memory::access(stage_list_byte, &value, 1, false))
				return "the stage list byte is unreadable";
			observation seen{pbd::hidden_selection::pinned_binary(), 0, 0, value};
			if (!guest_memory::read_word(save_object_slot, seen.save_slot))
				return "the save object slot is unreadable";
			if (!guest_memory::read_word(stage_list_pointer, seen.pointer))
				return "the stage list pointer is unreadable";
			if (const auto* reason = open_stages(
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
					"Stage list check failed (%s), executable known %u, save slot 0x%x, pointer 0x%x", reason, seen.pinned, seen.save_slot, seen.pointer);
				return reason;
			}
			applied_generation.store(generation, std::memory_order_release);
			pbd_stage_log.notice("Original stages available: stage-list byte 0x%02x -> 0x%02x", value, *stage_list_value(seen));
			return nullptr;
		}
		catch (...)
		{
			return "an exception occurred during stage setup";
		}
	}
} // namespace pbd::stage_rule
