#pragma once

// The attacks the player gave to each button.

#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace pbd::practice::controls
{
	// Apply gameplay remaps after consuming menu gestures. Directions and system buttons retain their native meanings;
	// L3 and R3 emit their assigned attacks when mapped and retain their click bits when unmapped.
	inline constexpr auto sources = pbd::controllers::settings::slot_bits;
	using button_map = std::array<std::uint16_t, sources.size()>;
	inline constexpr button_map defaults{pad_bits::square, pad_bits::triangle, pad_bits::cross, pad_bits::circle, 0, 0, 0, 0, 0, 0};
	inline constexpr std::size_t l3_slot = 8, r3_slot = 9;
	// PBD_PRACTICE_BUTTON_MAP: a comma-separated attack mask per slot, in `sources` order. Eight masks leave both stick clicks
	// off, as the launcher sends them while neither has an action.
	bool parse_mapping(std::string_view text, button_map& out);
	// A slot's attacks: the in-game menu's live mapping once the controller has published one (the same as the launcher's
	// saved mapping until the menu changes it), else the map Practice started with.
	inline std::uint16_t slot_attacks(const button_map& map, std::size_t slot) noexcept
	{
		if (!pbd::controllers::settings::mapping_changed().load(std::memory_order_acquire))
			return map[slot];
		return pbd::controllers::settings::slot_attacks(pbd::controllers::settings::attack_masks().load(std::memory_order_acquire),
			static_cast<unsigned>(slot));
	}
	// R3 is Practice's Remember until it has an action: in the fight an action on R3 wins, and Remember Position is the
	// Restart Settings row (SELECT+R3, read before the mapping, still restarts at the remembered position).
	inline bool r3_remembers(const button_map& map) noexcept
	{
		return slot_attacks(map, r3_slot) == 0;
	}
	inline bool l3_loads(const button_map& map) noexcept
	{
		return slot_attacks(map, l3_slot) == 0;
	}
	// How a hint names the way back to what was remembered: L3 alone, unless it has an action.
	inline const char* return_buttons(const button_map& map) noexcept
	{
		return l3_loads(map) ? "{l3}" : "{select}+{r3}";
	}
	inline std::uint16_t map_attacks(std::uint16_t raw, const button_map& map) noexcept
	{
		std::uint16_t result = raw & pad_bits::digital1;
		for (std::size_t i = 0; i < sources.size(); ++i)
		{
			const auto attacks = slot_attacks(map, i);
			if ((sources[i] & pbd::controllers::settings::stick_clicks) && attacks)
				result = static_cast<std::uint16_t>(result & ~sources[i]);
			if (raw & sources[i])
				result |= attacks;
		}
		return result;
	}
} // namespace pbd::practice::controls
