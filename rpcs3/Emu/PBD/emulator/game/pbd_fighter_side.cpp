#include "stdafx.h"
#include "pbd_native_call.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::fighter_side
{
	namespace
	{
		// Each fighter's projected screen X, and the side byte each battle update derives from the two.
		constexpr u32 actor_screen_x = 0x6c8, actor_input_side = 0x1c2;
	} // namespace

	bool read(const ppu_thread& owner, u64 generation, screen_sides& out) noexcept
	{
		try
		{
			const auto native_word = pbd::practice::native::word;
			const u32 mode = native_word(pbd::supported_game::game_mode_address), scene = native_word(pbd::supported_game::scene_address),
					  draw = native_word(game_address::fighter_draw);
			if (generation != static_cast<u64>(Emu.GetEmulationIdentifier()) ||
				get_current_cpu_thread() != &owner || !pbd::practice::native::boundary_ready(owner) ||
				(mode != 4 && mode != 10) || (scene != 16 && scene != 17) ||
				native_word(pbd::supported_game::toc - 0x1c88) != game_address::actor_pointers[0] ||
				native_word(game_address::actor_pointers[0]) != game_address::actor(0) || native_word(game_address::actor_pointers[1]) != game_address::actor(1) ||
				native_word(pbd::supported_game::toc - 0x1c18) != game_address::fighter_draw ||
				draw == ~0u || (draw & 0xc0) != 0xc0)
				return false;
			// The code that projects each fighter's screen X and the rule that compares the two, by digest.
			thread_local u64 verified_generation = ~u64{0};
			if (verified_generation != generation)
			{
				if (!pbd::practice::native::body_matches(0x28ab40, 0x180,
						"b512df8237bf41386abae956e1fb9a6b4662bbca6cefd2f12637ea401dd86b57") ||
					!pbd::practice::native::body_matches(0x808d8, 0x24,
						"d3c85c3e148fc65edfbeff07de5b6c29a2bcc07a51391668d247f58303c5040c"))
					return false;
				verified_generation = generation;
			}
			screen_sides sample;
			for (u32 side = 0; side < 2; ++side)
			{
				const u32 actor = side ? game_address::actor(1) : game_address::actor(0);
				const u32 model = native_word(actor + 0x8a4);
				be_t<s32> x{};
				if (!model || model == ~0u || !vm::try_access(actor + actor_screen_x, &x, sizeof(x), false))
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
		catch (...)
		{
			return false;
		}
	}

	// Which way each fighter's input is read. The battle update takes the side from actor_input_side before any fighter
	// reads input, so at a boundary it is exactly the side the next frame converts with.
	bool read_input(u64 generation, input_sides& out) noexcept
	{
		try
		{
			const auto native_word = pbd::practice::native::word;
			const auto native_byte = pbd::practice::native::byte;
			const u32 mode = native_word(pbd::supported_game::game_mode_address), scene = native_word(pbd::supported_game::scene_address);
			if (!pbd::practice::native::supported() || generation != static_cast<u64>(Emu.GetEmulationIdentifier()) ||
				(mode != 4 && mode != 10) || (scene != 16 && scene != 17) ||
				native_word(pbd::supported_game::toc - 0x7ef0) != game_address::actor_pointers[0] ||
				native_word(game_address::actor_pointers[0]) != game_address::actor(0) || native_word(game_address::actor_pointers[1]) != game_address::actor(1))
				return false;
			thread_local u64 verified_generation = ~u64{0};
			if (verified_generation != generation)
			{
				constexpr u32 table = game_address::stick_directions;
				constexpr std::array<u16, 18> directions{0xc000, 0x4000, 0x6000, 0x8000, 0, 0x2000, 0x9000, 0x1000, 0x3000,
					0x6000, 0x4000, 0xc000, 0x2000, 0, 0x8000, 0x3000, 0x1000, 0x9000};
				if (!pbd::practice::native::body_matches(0x808d8, 0x24, "d3c85c3e148fc65edfbeff07de5b6c29a2bcc07a51391668d247f58303c5040c") ||
					!pbd::practice::native::body_matches(0x808fc, 0x14, "d7da991367817bce59d1f84db1eb40e6be40dcae4afbe8fb9fbce60b2e79904c") ||
					!pbd::practice::native::body_matches(0x15504, 0x10, "2dcd836a2cb2dfec18e003d670743df7f7e169e62fc781e2cd9637b4118212bd") ||
					!pbd::practice::native::body_matches(0xed09c, 0x40, "f1a0af66022e6a0c79ae106ce547f007142333cb407c16a03625ed4e73f7f13e") ||
					!pbd::practice::native::body_matches(0xed1ec, 0x20, "5a7ca4bdb6adf81ea63279e263149373c3b2cddf56b18e64babc9e7214970d6f") ||
					native_word(pbd::supported_game::toc - 0x561c) != table)
					return false;
				for (u32 at = 0; at < directions.size(); ++at)
					if (pbd::practice::native::halfword(table + at * 2) != directions[at])
						return false;
				verified_generation = generation;
			}
			input_sides sample;
			for (u32 side = 0; side < 2; ++side)
			{
				const u32 value = native_byte((side ? game_address::actor(1) : game_address::actor(0)) + actor_input_side);
				if (value > 1)
					return false;
				sample.on_right[side] = value == 1;
			}
			if (generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
				return false;
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
} // namespace pbd::fighter_side
