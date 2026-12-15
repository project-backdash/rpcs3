#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <cstdint>
#include <optional>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

// Apply the same stage-list setting on both peers at session start.
namespace pbd::stage_rule
{
	// The stage-list byte is included in the session start digest.
	inline constexpr std::uint32_t stage_list_byte = pbd::supported_game::save_image + 0x4a;
	// Locate the setting through the session save object.
	inline constexpr std::uint32_t save_object = game_address::save_object;
	inline constexpr std::uint32_t save_object_slot = pbd::supported_game::toc - 0x173c;
	inline constexpr std::uint32_t stage_list_pointer = save_object + 0x230;
	// Address of the setting value used by this rule.
	inline constexpr std::uint32_t stage_list_setting = save_object + 0x230;
	// The stage-list bit included in session sync.
	inline constexpr std::uint8_t original_stages = 0x10;

	// Stage identifiers from the Original row.
	constexpr bool original(std::uint32_t stage) noexcept
	{
		return stage <= 0x0d || stage == 0x0f;
	}

	// Stage identifiers allowed for direct load.
	constexpr bool loadable(std::uint32_t stage) noexcept
	{
		return original(stage) || (stage >= 0x11 && stage <= 0x22) || stage == 0x25;
	}

	// What the rule reads before it writes.
	struct observation
	{
		// The supported executable, with no emulator patches applied.
		bool pinned = false;
		std::uint32_t save_slot = 0, pointer = 0, setting = 0;
		std::uint8_t value = 0;
	};

	// Set the stage-list bit and preserve other bits; reject unexpected state.
	constexpr std::optional<std::uint8_t> stage_list_value(const observation& seen) noexcept
	{
		if (!seen.pinned || seen.save_slot != save_object || seen.pointer != stage_list_byte || seen.setting != stage_list_byte)
			return {};
		return static_cast<std::uint8_t>(seen.value | original_stages);
	}
} // namespace pbd::stage_rule
