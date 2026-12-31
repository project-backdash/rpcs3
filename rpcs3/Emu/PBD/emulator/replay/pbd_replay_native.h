#pragma once

#include "util/types.hpp"
#include "Emu/PBD/core/game/pbd_supported_game.h"

class ppu_thread;

// Specific stock setters for match resources and local Practice loads.
namespace pbd::replay_native
{
	// The stock routines the resource requests call: a side's character row, the stage, and the game mode with its next
	// scene (Practice stage loads use the last two as well). The scene manager's routine then carries the request out;
	// pbd::replay_memory::resource_handoff lies inside it.
	inline constexpr u32 row_setter = 0x5ab44, stage_setter = 0x1328c, flow_setter = 0x25da54, scene_handler = 0x53c88;
	// The title's vitality setup, which reads the per-side handicap halfwords and computes vitality itself.
	inline constexpr u32 vitality_setup = 0x12544;
	// Open immediately after service_owner succeeds, before any guest write; defer new scheduler work until the callback returns.
	// Nested scopes restore the previous owner without servicing between guest calls.
	class owner_guard
	{
		const ppu_thread* m_previous;

	public:
		explicit owner_guard(const ppu_thread& owner) noexcept;
		~owner_guard() noexcept;
		owner_guard(const owner_guard&) = delete;
		owner_guard& operator=(const owner_guard&) = delete;
	};
	bool service_owner(ppu_thread& owner, u64 generation, const char** refusal = nullptr) noexcept;
	struct choices
	{
		u32 left = 0, right = 0, stage = 0;
	};
	enum class resource_mode : u32
	{
		versus = pbd::supported_game::versus_mode,
		practice = pbd::supported_game::practice_mode
	};
	bool apply_handicap_options(ppu_thread& owner, u64 generation, u32 left_percent, u32 right_percent, bool* write_started = nullptr) noexcept;
	bool can_prepare_resources(ppu_thread& owner, u64 generation, const choices& selected, const char** refusal = nullptr,
		resource_mode mode = resource_mode::versus) noexcept;
	bool prepare_resources(ppu_thread& owner, u64 generation, const choices& selected, const char** refusal = nullptr,
		resource_mode mode = resource_mode::versus) noexcept;
	bool can_continue_resource_handoff(ppu_thread& owner, u64 generation, const choices& selected) noexcept;
	bool check_match_initializer(ppu_thread& owner, u64 generation, const choices& selected, const char** refusal = nullptr,
		u32* scheduler_flags = nullptr, bool* scheduler_preemption = nullptr) noexcept;
} // namespace pbd::replay_native
