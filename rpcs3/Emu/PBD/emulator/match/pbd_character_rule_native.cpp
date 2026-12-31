#include "stdafx.h"
#include "pbd_character_rule_native.h"
#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include <atomic>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

LOG_CHANNEL(pbd_character_log, "PBD Character rule");

namespace pbd::character_rule
{
	namespace
	{
		std::atomic<u64> rule_generation{0};
		std::atomic<bool> ban{false};
		// The code each selection probe depends on, by digest.
		constexpr code_digest::site<4> availability_code{
			{0x59010, 0xaf534, 0xb0b68, confirmation_link}, code_digest::parse("c78b1419e740ca78ca4c38b84da01d9f0acd751b9dc07c6a2f6fc1b0fc29f038")};
		constexpr code_digest::site<4> saved_fighter_code{{0xb16c4, saved_fighter_reader, 0x5aa54, 0x5aa70},
			code_digest::parse("3741965f2c00570a53c16d7a7cb52ab1920f02d471b8527b407872656ad75603")};
		u32 checked_word(u64 address)
		{
			return address <= 0xffffffffu ? guest_memory::word(static_cast<u32>(address)) : ~0u;
		}
		call selection_call(ppu_thread& owner, u64 record, u32 character, bool pinned)
		{
			return {rule_generation.load(), static_cast<u64>(Emu.GetEmulationIdentifier()), owner.id, owner.gpr[2],
				checked_word(supported_game::game_mode_address), checked_word(supported_game::scene_address), checked_word(supported_game::subscene_address),
				checked_word(game_address::select_grid_mode), owner.lr, character, record, checked_word(record), pinned};
		}
		action availability(ppu_thread& owner, bool can_skip)
		{
			const u64 record = owner.lr == selection_link ? owner.gpr[11] : owner.gpr[31] - 4;
			const bool pinned = can_skip && pbd::hidden_selection::pinned_binary() && pbd::guest_code::matches(availability_code);
			const auto observed = selection_call(owner, record, jinpachi, pinned);
			const auto result = selection_predicate(rule::ban_jinpachi, observed);
			if (result == predicate::unverified)
			{
				pbd_character_log.error(
					"A fighter's availability was asked from an unexpected place: generation %u/%u owner 0x%x toc 0x%x mode %u scene %u/%u grid %u "
					"link 0x%x record 0x%x cursor %u, skippable %u pinned %u",
					observed.generation, observed.active_generation, observed.owner, observed.toc, observed.mode, observed.scene, observed.subscene,
					observed.grid_mode, observed.link, observed.record, observed.cursor, can_skip, observed.pinned);
				return action::refused;
			}
			// The emulator answers this check itself: whether the fighter may be picked under the session's rule.
			owner.gpr[3] = result == predicate::available ? 1 : 0;
			return action::skip;
		}
		action saved_fighter(ppu_thread& owner, bool can_skip)
		{
			const u64 side = owner.gpr[3], record = owner.gpr[31];
			const u32 row = side <= 1 ? checked_word(game_address::selected_rows[0] + 4u * static_cast<u32>(side)) : ~0u;
			if (side > 1 || row > supported_game::max_character_row || record > 0xffffffffu || !can_skip || !pbd::hidden_selection::pinned_binary() ||
				checked_word(game_address::selected_rows_toc_slot) != game_address::selected_rows[0] || !pbd::guest_code::matches(saved_fighter_code))
				return action::refused;
			const u32 address = game_address::character_row(row);
			if (!vm::check_addr(address, vm::page_readable, 2))
				return action::refused;
			const u32 character = +vm::read16(address);
			const auto result = saved_character_predicate(rule::ban_jinpachi,
				selection_call(owner, record, character, true), static_cast<u32>(side));
			if (result == predicate::unverified || character > jinpachi)
				return action::refused;
			if (result == predicate::stock)
				return action::stock;
			// The emulator answers this check itself: a banned saved fighter is not restored.
			owner.gpr[3] = 0;
			return action::skip;
		}
		void trace_selection(ppu_thread& owner, u64 generation)
		{
			if (!pbd_character_log.trace || generation != static_cast<u64>(Emu.GetEmulationIdentifier()) || owner.id != supported_game::main_ppu_id ||
				get_current_cpu_thread() != &owner || owner.gpr[2] != supported_game::toc ||
				checked_word(supported_game::game_mode_address) != supported_game::versus_mode ||
				checked_word(supported_game::scene_address) != supported_game::scene::character_select ||
				checked_word(supported_game::subscene_address) != supported_game::scene::nothing_pending ||
				checked_word(game_address::select_grid_mode) != game_address::fighter_grid || !pbd::hidden_selection::pinned_binary())
				return;
			const u64 available = (u64{checked_word(game_address::character_unlocks)} << 32) | checked_word(game_address::character_unlocks + 4);
			for (u32 side = 0; side < 2; ++side)
			{
				const u32 record = game_address::select_record(side);
				pbd_character_log.trace("Select counter=%u side=%u cursor=%u panel=%u base=%u row=%u pick=%u state=%u "
										"available=%x seed=%x ban=%u",
					checked_word(pbd::supported_game::frame_counter), side, checked_word(record),
					checked_word(record + 4), checked_word(record + 8), checked_word(record + 0x10),
					checked_word(record + 0x48), checked_word(record + 0x20) >> 24, available,
					checked_word(owner.gpr[13] - supported_game::random_tls::seed_before_r13), banned(generation) ? 1u : 0u);
			}
		}
	} // namespace

	void configure(u64 generation, bool ban_jinpachi) noexcept
	{
		rule_generation.store(0, std::memory_order_release);
		ban.store(ban_jinpachi, std::memory_order_release);
		rule_generation.store(generation, std::memory_order_release);
	}
	bool banned(u64 generation) noexcept
	{
		return generation && rule_generation.load(std::memory_order_acquire) == generation && ban.load(std::memory_order_acquire);
	}
	bool normalize(ppu_thread& owner, u64 generation) noexcept
	{
		try
		{
			if (!banned(generation))
			{
				trace_selection(owner, generation);
				return true;
			}
			if (generation != static_cast<u64>(Emu.GetEmulationIdentifier()) || owner.id != supported_game::main_ppu_id ||
				get_current_cpu_thread() != &owner || owner.gpr[2] != supported_game::toc)
				return false;
			const auto scene = guest_memory::read<u32>(supported_game::scene_address);
			if (!scene)
				return false;
			if (*scene != supported_game::scene::character_select)
				return true;
			if (guest_memory::read<u32>(supported_game::subscene_address) != supported_game::scene::nothing_pending ||
				guest_memory::read<u32>(supported_game::game_mode_address) != supported_game::versus_mode || !pbd::hidden_selection::pinned_binary())
				return false;
			const auto tables = pbd::hidden_selection::read_native_tables();
			if (!tables)
				return false;
			struct change
			{
				u32 record;
				selection_plan plan;
			};
			std::array<change, 2> changes{};
			for (u32 side = 0; side < changes.size(); ++side)
			{
				const u32 record = game_address::select_record(side);
				std::array<be_t<u32>, 5> selected{};
				be_t<u64> private_mask{};
				if (!pbd::guest_memory::access(record, selected.data(), sizeof(selected), false) ||
					!pbd::guest_memory::access(record + 0x28, &private_mask, sizeof(private_mask), false))
					return false;
				const auto plan = initial_selection(*tables, u32{selected[0]}, u32{selected[1]},
					u32{selected[2]}, u32{selected[4]}, u64{private_mask});
				if (!plan || !vm::check_addr(record, vm::page_writable, sizeof(selected)))
					return false;
				changes[side] = {record, *plan};
			}
			// Validate both records before either plan changes guest selection state.
			for (const auto& change : changes)
			{
				if (change.plan.move)
					vm::write32(change.record, change.plan.cursor);
				if (change.plan.preview)
				{
					vm::write32(change.record + 8, change.plan.base);
					vm::write32(change.record + 0x10, change.plan.row);
				}
				if (change.plan.reroute)
					vm::write32(change.record + 4, change.plan.panel);
			}
			trace_selection(owner, generation);
			return true;
		}
		catch (...)
		{
			pbd_character_log.error("Character selection normalization failed");
			return false;
		}
	}
	action event(ppu_thread& owner, u32 address, bool can_skip) noexcept
	{
		if (!banned(static_cast<u64>(Emu.GetEmulationIdentifier())))
			return action::stock;
		try
		{
			action result = action::stock;
			if (address == availability_check && owner.gpr[3] == jinpachi && (owner.lr == selection_link || owner.lr == confirmation_link))
				result = availability(owner, can_skip);
			else if (address == saved_fighter_reader && owner.lr == saved_fighter_link)
				result = saved_fighter(owner, can_skip);
			if (result == action::refused)
				pbd_character_log.error("Character eligibility call is unverified at 0x%x", address);
			return result;
		}
		catch (...)
		{
			pbd_character_log.error("Character eligibility call failed at 0x%x", address);
			return action::refused;
		}
	}
} // namespace pbd::character_rule
