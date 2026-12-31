#pragma once

#include "Emu/PBD/core/input/pbd_controller_settings.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace pbd::controllers::settings
{
	bool is_attack(std::string_view assignment) noexcept;

	// "Left Punch (1)" for an attack, "1+2" for a combination.
	std::string action_words(std::string_view action);

	// An action's button column with no button in it.
	inline constexpr std::string_view no_button = "\xE2\x80\x94";

	// The limbs an action uses, bit 0 for 1 (Left Punch) to bit 3 for 4 (Right Kick): the lit dots of its row's limb icon.
	inline constexpr std::uint32_t limbs(std::string_view action) noexcept
	{
		std::uint32_t out = 0;
		for (const char c : action)
			if (c >= '1' && c <= '4')
				out |= 1u << (c - '1');
		return out;
	}

	// What a slot's choice did: the action moved onto it, nothing (the slot does it already), or nothing because the slot holds
	// an attack no other slot does.
	enum class assigned : std::uint8_t
	{
		changed,
		unchanged,
		last_attack
	};

	// The pressed slot takes the action; the slot that held it takes the pressed slot's old job, so each action ends up
	// on one button. An out-of-range slot does nothing. An attack cannot lose its last button.
	assigned assign_slot(layout& mapping, std::string_view action, std::uint32_t slot);

	// No button does `action` any more. Whether one did.
	bool unassign(layout& mapping, std::string_view action);

	// The slots that do `action`, as glyph tokens for the overlay's rich text ("{square}", "{l1}/{r2}"), or by name.
	std::string slot_tokens(const layout& mapping, std::string_view action, bool words);
} // namespace pbd::controllers::settings
