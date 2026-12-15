#pragma once

#include "Emu/PBD/emulator/game/pbd_native_call.h"

namespace pbd::game_lifecycle::detail
{
	// The game's full reset: its entry, the kind Restart asks it for, and the two phases the placement writes at.
	constexpr u32 reset_entry = 0x159f0, full_reset_kind = 0x14, reset_phase = 0x15f5c, wall_phase = 0x16018;
	struct collision_view
	{
		u32 source = 0, query = 0, objects = 0, count = 0;
		u64 digest = 0;
		pbd::practice::walls::boundary geometry;
		bool floor_only = false;
	};
	// The restart running on this thread, from reset_scope until its receipt. The reset phases call back on the same
	// thread inside the native call, so this belongs to the thread rather than to the session.
	struct reset_progress
	{
		const practice_reset* command = nullptr;
		const collision_view* collision = nullptr;
		bool phase_seen = false, phase_ok = false;
		const char* placement_failure = nullptr;
		// Wall restarts only: the rough pair written at reset_phase, before the pose pass (rough_placement).
		bool provisional_seen = false, provisional_ok = false;
		std::array<actor_placement, 2> phase_positions{};
		std::optional<sides_sample> phase_sides;
	};
	extern thread_local reset_progress current_reset;

	// The clearance the Restart Position menu tests a wall position with, and the separation of every wall restart.
	constexpr float wall_menu_clearance = 750.f, wall_pair_separation = 2000.f;
	struct reset_scope
	{
		explicit reset_scope(const practice_reset& command, const collision_view* collision = nullptr)
		{
			current_reset = {.command = &command, .collision = collision};
		}
		~reset_scope()
		{
			current_reset.command = nullptr;
			current_reset.collision = nullptr;
		}
	};
	bool same_scope(const scope& lifetime) noexcept;
	bool coordinate_valid(u32 bits) noexcept;
	bool read_position(u32 actor, actor_placement& out) noexcept;
	bool placement_replicas_match(u32 actor, const actor_placement& position) noexcept;
	std::array<u32, 2> actors() noexcept;
	bool token_matches(const placement_token& token, const scope& lifetime) noexcept;
	std::optional<std::array<actor_placement, 2>> read_centre_pair() noexcept;
	bool centre_basis_matches() noexcept;
	bool wall_target(placement target) noexcept;
	// Reads the stage's imported collision collection. A report receives refusal details or the polygons and wall reading.
	std::optional<collision_view> read_collision(const scope& lifetime, wall_report* report, bool check_floor = false);
	bool same_collision(const collision_view& a, const collision_view& b) noexcept;
	pbd::practice::walls::position wall_position(placement target) noexcept;
	std::optional<placement_token> wall_destination(const collision_view& arena, const practice_reset& command);
	std::optional<placement_token> rough_wall_pair(const collision_view& arena, const practice_reset& command);
	bool wall_choice_available(placement target, const scope& lifetime);
	bool at_phase(const ppu_thread& ppu, u32 phase) noexcept;
	bool own_tables_qualified();
	bool bind_own_tables(ppu_thread& ppu);
	bool write_pair(const placement_token& destination, std::array<actor_placement, 2>& written) noexcept;
} // namespace pbd::game_lifecycle::detail
