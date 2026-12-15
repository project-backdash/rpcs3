#include "stdafx.h"
#include "pbd_practice_reset_internal.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::game_lifecycle
{
	using namespace detail;
	namespace
	{
		void rough_placement(ppu_thread& ppu)
		{
			// Wall restarts also write the rough pair at reset_phase, so the pose pass builds bones there and the
			// camera reads the fighters on the right sides; the exact pair at wall_phase stays the authority.

			if (current_reset.provisional_seen || current_reset.phase_seen)
				return;
			current_reset.provisional_seen = true;
			if (!current_reset.collision || !at_phase(ppu, reset_phase))
				return;
			try
			{
				// execute() read this collection moments ago inside the same native call; wall_phase reads it again.
				const auto rough = rough_wall_pair(*current_reset.collision, *current_reset.command);
				std::array<actor_placement, 2> written{};
				current_reset.provisional_ok = rough && token_matches(*rough, current_reset.command->lifetime) && write_pair(*rough, written);
			}
			catch (...)
			{
				current_reset.provisional_ok = false;
				current_reset.placement_failure = "provisional_placement_exception";
			}
		}

	} // namespace
	void placement_phase(ppu_thread& ppu, u32 address) noexcept
	{
		if (!current_reset.command)
			return;
		const bool wall = wall_target(current_reset.command->target);
		if (wall && address == reset_phase)
		{
			rough_placement(ppu);
			return;
		}
		if (current_reset.phase_seen)
			return;
		const u32 expected_phase = wall ? wall_phase : reset_phase;
		if (address != expected_phase)
			return;
		current_reset.phase_seen = true;
		if (!at_phase(ppu, expected_phase))
			return;
		if (current_reset.command->target == placement::native_start)
		{
			const auto pair = actors();
			current_reset.phase_ok = pair == std::array<u32, 2>{game_address::actor(0), game_address::actor(1)};
			for (u32 side = 0; side < 2 && current_reset.phase_ok; ++side)
				current_reset.phase_ok &= read_position(pair[side], current_reset.phase_positions[side]);
			return;
		}
		placement_token destination;
		if (current_reset.command->target == placement::remembered || current_reset.command->target == placement::random)
		{
			if (!current_reset.command->remembered || !token_matches(*current_reset.command->remembered, current_reset.command->lifetime))
				return;
			if (current_reset.command->target == placement::random)
			{
				try
				{
					const auto current = read_collision(current_reset.command->lifetime, nullptr, true);
					if (!current || !current_reset.collision || !same_collision(*current_reset.collision, *current))
						return;
				}
				catch (...)
				{
					current_reset.phase_ok = false;
					current_reset.placement_failure = "random_placement_collision_exception";
					return;
				}
			}
			destination = *current_reset.command->remembered;
			destination.positions = pbd::practice::arranged(destination.positions, current_reset.command->variant);
		}
		else if (current_reset.command->target == placement::centre)
		{
			const auto pair = read_centre_pair();
			if (!pair)
				return;
			destination.lifetime = current_reset.command->lifetime;
			destination.actors = actors();
			destination.positions = pbd::practice::arranged(*pair, current_reset.command->variant);
		}
		else if (wall && current_reset.collision)
		{
			try
			{
				current_reset.phase_sides = read_sides();
				const auto current = read_collision(current_reset.command->lifetime, nullptr);
				if (!current || !same_collision(*current_reset.collision, *current))
					return;
				const auto exact = wall_destination(*current, *current_reset.command);
				if (!exact || !token_matches(*exact, current_reset.command->lifetime))
					return;
				destination = *exact;
			}
			catch (...)
			{
				current_reset.phase_ok = false;
				current_reset.placement_failure = "wall_placement_collision_exception";
				return;
			}
		}
		else
			return;
		// Centre and Remember follow the actor initializers; wall clearance waits for the reset's first pose pass,
		// without an extra game frame.
		current_reset.phase_ok = write_pair(destination, current_reset.phase_positions);
	}
	sides_sample read_sides() noexcept
	{
		using pbd::practice::native::word;
		sides_sample out;
		for (u32 side = 0; side < 2; ++side)
		{
			const u32 actor = side ? game_address::actor(1) : game_address::actor(0);
			auto& fighter = out.fighters[side];
			fighter.x = word(actor + 0x760);
			fighter.z = word(actor + 0x768);
			fighter.projected = word(actor + 0x6c8);
			fighter.right = pbd::practice::native::byte(actor + 0x1c3);
			fighter.move = word(actor + 0xc4);
			// Bone 0's world translation, where collision_body and the camera tracker read it.
			const u32 owner = word(actor + 0x8a4);
			const u32 matrices = owner && owner != ~0u && !(owner & 3) ? word(owner + 0x10) : ~0u;
			if (matrices && matrices != ~0u && !(matrices & 15))
			{
				fighter.bone_x = word(matrices + 0x70);
				fighter.bone_z = word(matrices + 0x78);
			}
		}
		out.camera_mode = word(game_address::camera + 0x18c);
		out.camera_yaw = word(game_address::camera_view + 0x2c);
		out.camera_frames = word(game_address::camera_view + 0x48);
		for (u32 at = 0; at < 3; ++at)
		{
			out.eye[at] = word(game_address::camera_view + at * 4);
			out.target[at] = word(game_address::camera_target + at * 4);
		}
		out.flip_flag = pbd::practice::native::byte(game_address::side_flip_flag);
		out.flip_mode = word(game_address::side_flip_mode);
		return out;
	}
} // namespace pbd::game_lifecycle
