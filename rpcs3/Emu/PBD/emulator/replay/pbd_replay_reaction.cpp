#include "stdafx.h"
#include "pbd_replay_carry.h"
#include "pbd_replay_carry_guard.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"

LOG_CHANNEL(pbd_carry_log, "PBD_REPLAY_CARRY");

namespace pbd::replay_carry
{
	namespace mem = pbd::replay_memory;
	namespace
	{
		bool condition_halfword(u32 actor, u32 offset, std::uint8_t& value)
		{
			const std::optional<u16> word = guest_memory::read<u16>(actor + offset);
			if (!word || *word > 1)
				return false;
			value = static_cast<std::uint8_t>(*word);
			return true;
		}
		bool write_condition(u32 actor, u32 offset, std::uint8_t value)
		{
			be_t<u16> word = value;
			return value <= 1 && vm::try_access(actor + offset, &word, sizeof(word), true);
		}
	} // namespace
	bool read_actor_reaction_conditions(ppu_thread& ppu, u64 generation, actor_reaction_conditions& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the actor reaction conditions", [&]() -> bool
			{
				constexpr std::array signatures{mem::reaction_conditions_update};
				if (!actor_context(ppu, generation, signatures))
					return false;
				actor_reaction_conditions sample;
				for (u32 side = 0; side < 2; ++side)
				{
					const auto actor = mem::actors + side * mem::actor_stride;
					if (!condition_halfword(actor, actor_field::reaction_command_11e, sample.command_11e[side]) ||
						!condition_halfword(actor, actor_field::reaction_command_22, sample.command_22[side]))
						return false;
				}
				out = sample;
				return true;
			});
	}
	bool apply_actor_reaction_conditions(
		ppu_thread& ppu, u64 generation, const actor_reaction_conditions& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the actor reaction conditions", [&]() -> bool
			{
				actor_reaction_conditions observed;
				if (!at_game_start(ppu, generation) ||
					!read_actor_reaction_conditions(ppu, generation, observed))
					return false;
				for (u32 side = 0; side < 2; ++side)
				{
					const auto actor = mem::actors + side * mem::actor_stride;
					if (!write_condition(actor, actor_field::reaction_command_11e, saved.command_11e[side]) ||
						!write_condition(actor, actor_field::reaction_command_22, saved.command_22[side]))
						return false;
				}
				return read_actor_reaction_conditions(ppu, generation, observed) &&
			           observed.command_11e == saved.command_11e && observed.command_22 == saved.command_22;
			});
	}
	bool read_actor_last_reaction_code(ppu_thread& ppu, u64 generation, actor_last_reaction_code& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the actor last reaction codes", [&]() -> bool
			{
				constexpr std::array signatures{mem::last_reaction_update};
				if (!actor_context(ppu, generation, signatures))
					return false;
				actor_last_reaction_code sample;
				for (u32 side = 0; side < 2; ++side)
				{
					be_t<u16> code{};
					if (!vm::try_access(mem::actors + side * mem::actor_stride + actor_field::last_reaction_code, &code,
							sizeof(code), false))
						return false;
					sample.codes[side] = code;
				}
				out = sample;
				return true;
			});
	}
	bool apply_actor_last_reaction_code(ppu_thread& ppu, u64 generation, const actor_last_reaction_code& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the actor last reaction codes", [&]() -> bool
			{
				actor_last_reaction_code observed;
				if (!at_game_start(ppu, generation) ||
					!read_actor_last_reaction_code(ppu, generation, observed))
					return false;
				for (u32 side = 0; side < 2; ++side)
				{
					be_t<u16> code = saved.codes[side];
					if (!vm::try_access(mem::actors + side * mem::actor_stride + actor_field::last_reaction_code, &code,
							sizeof(code), true))
						return false;
				}
				return read_actor_last_reaction_code(ppu, generation, observed) && observed.codes == saved.codes;
			});
	}
} // namespace pbd::replay_carry
