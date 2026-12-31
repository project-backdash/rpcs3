#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_fighter_side.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"

namespace pbd::fighter_side
{
	bool read(const ppu_thread& owner, u64 generation, screen_sides& out) noexcept
	{
		try
		{
			using pbd::guest_memory::word;
			const u32 mode = word(pbd::supported_game::game_mode_address), scene = word(pbd::supported_game::scene_address),
					  draw = word(game_address::fighter_draw);
			if (generation != static_cast<u64>(Emu.GetEmulationIdentifier()) ||
				get_current_cpu_thread() != &owner || !pbd::practice::native::boundary_ready(owner) ||
				(mode != pbd::supported_game::versus_mode && mode != pbd::supported_game::practice_mode) || !pbd::supported_game::battle_scene(scene) ||
				word(game_address::projection_actor_pointers_toc_slot) != game_address::actor_pointers[0] ||
				word(game_address::actor_pointers[0]) != game_address::actor(0) || word(game_address::actor_pointers[1]) != game_address::actor(1) ||
				word(game_address::fighter_draw_toc_slot) != game_address::fighter_draw ||
				draw == ~0u || (draw & 0xc0) != 0xc0)
				return false;
			// The code that projects each fighter's screen X and the rule that compares the two, by digest.
			thread_local u64 verified_generation = ~u64{0};
			if (verified_generation != generation)
			{
				if (!pbd::guest_code::body_matches(screen_projection, 0x180,
						"b512df8237bf41386abae956e1fb9a6b4662bbca6cefd2f12637ea401dd86b57") ||
					!pbd::guest_code::body_matches(side_rule, 0x24,
						"d3c85c3e148fc65edfbeff07de5b6c29a2bcc07a51391668d247f58303c5040c"))
					return false;
				verified_generation = generation;
			}
			screen_sides sample;
			for (u32 side = 0; side < 2; ++side)
			{
				const u32 actor = side ? game_address::actor(1) : game_address::actor(0);
				const u32 model = word(actor + actor_field::model);
				be_t<s32> x{};
				if (!model || model == ~0u || !pbd::guest_memory::access(actor + actor_field::screen_x, &x, sizeof(x), false))
					return false;
				sample.projected_x[side] = x;
			}
			if (sample.projected_x[0] == sample.projected_x[1] ||
				generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
				return false;
			sample.on_right = {sample.projected_x[0] > sample.projected_x[1], sample.projected_x[1] > sample.projected_x[0]};
			out = sample;
			return true;
		}
		catch (const std::bad_alloc&)
		{
			// The digest check is the only allocation; without it the sides read as unknown.
			return false;
		}
	}

	// Which way each fighter's input is read. The battle update takes the side from actor_field::input_side before any
	// fighter reads input, so at a boundary it is exactly the side the next frame converts with.
	bool read_input(u64 generation, input_sides& out) noexcept
	{
		try
		{
			using pbd::guest_memory::byte;
			using pbd::guest_memory::word;
			const u32 mode = word(pbd::supported_game::game_mode_address), scene = word(pbd::supported_game::scene_address);
			if (!pbd::supported_executable::running() || generation != static_cast<u64>(Emu.GetEmulationIdentifier()) ||
				(mode != pbd::supported_game::versus_mode && mode != pbd::supported_game::practice_mode) || !pbd::supported_game::battle_scene(scene) ||
				word(game_address::battle_actor_pointers_toc_slot) != game_address::actor_pointers[0] ||
				word(game_address::actor_pointers[0]) != game_address::actor(0) || word(game_address::actor_pointers[1]) != game_address::actor(1))
				return false;
			thread_local u64 verified_generation = ~u64{0};
			if (verified_generation != generation)
			{
				constexpr u32 table = game_address::stick_directions;
				constexpr std::array<u16, 18> directions{0xc000, 0x4000, 0x6000, 0x8000, 0, 0x2000, 0x9000, 0x1000, 0x3000,
					0x6000, 0x4000, 0xc000, 0x2000, 0, 0x8000, 0x3000, 0x1000, 0x9000};
				if (!pbd::guest_code::body_matches(side_rule, 0x24, "d3c85c3e148fc65edfbeff07de5b6c29a2bcc07a51391668d247f58303c5040c") ||
					!pbd::guest_code::body_matches(input_side_code[0], 0x14, "d7da991367817bce59d1f84db1eb40e6be40dcae4afbe8fb9fbce60b2e79904c") ||
					!pbd::guest_code::body_matches(input_side_code[1], 0x10, "2dcd836a2cb2dfec18e003d670743df7f7e169e62fc781e2cd9637b4118212bd") ||
					!pbd::guest_code::body_matches(input_side_code[2], 0x40, "f1a0af66022e6a0c79ae106ce547f007142333cb407c16a03625ed4e73f7f13e") ||
					!pbd::guest_code::body_matches(input_side_code[3], 0x20, "5a7ca4bdb6adf81ea63279e263149373c3b2cddf56b18e64babc9e7214970d6f") ||
					word(game_address::stick_directions_toc_slot) != table)
					return false;
				for (u32 at = 0; at < directions.size(); ++at)
					if (pbd::guest_memory::halfword(table + at * 2) != directions[at])
						return false;
				verified_generation = generation;
			}
			input_sides sample;
			for (u32 side = 0; side < 2; ++side)
			{
				const u32 value = byte((side ? game_address::actor(1) : game_address::actor(0)) + actor_field::input_side);
				if (value > 1)
					return false;
				sample.on_right[side] = value == 1;
			}
			if (generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
				return false;
			out = sample;
			return true;
		}
		catch (const std::bad_alloc&)
		{
			// The digest check is the only allocation; without it the sides read as unknown.
			return false;
		}
	}
} // namespace pbd::fighter_side
