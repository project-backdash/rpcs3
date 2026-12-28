#pragma once

#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/practice/pbd_practice_walls.h"
#include "Emu/PBD/emulator/game/pbd_game_lifecycle.h"

namespace pbd::game_lifecycle::detail
{
	// The game's full reset: its entry and the kind Restart asks it for. The placement writes at reset_phase and wall_phase.
	constexpr u32 reset_entry = pbd::replay_memory::match_initialize, full_reset_kind = 0x14;
	// The title's routine that clears Practice's damage and command statistics.
	constexpr u32 statistics_clear = 0x2d844;
	// The stock centre placement, whose constants read_centre_pair reads (game_address::centre_placement_constants).
	constexpr u32 centre_placement = 0x1b3a4;
	// The routine that returns the move table loaded for a fighter's port, the one that binds the fighter to a table and
	// its animation banks, and the bank setup that binding ends by running.
	constexpr u32 own_table_entry = 0x2a92c, own_table_bind = 0x13cc8, own_table_banks = 0x13c34;
	// The pose code a wall restart relies on, checked by digest.
	constexpr std::array<u32, 4> pose_code{0x14c4c, 0x28c0f0, 0x28de50, 0x28dcd4};
	struct collision_view
	{
		u32 source = 0, query = 0, objects = 0, count = 0;
		pbd::fnv1a64 digest;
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
