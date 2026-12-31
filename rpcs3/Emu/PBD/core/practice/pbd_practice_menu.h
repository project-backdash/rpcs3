#pragma once

#include "Emu/PBD/core/practice/pbd_practice_menu_model.h"

#include <vector>

namespace pbd::practice::menu
{
	struct choice_list
	{
		std::vector<pbd::practice::menu_option> options;
		std::uint32_t current = 0;
	};
	void append(choice_list& out, std::string text, std::string help, bool is_default = false, std::string note = {});
	// A name cut to fit a menu value: at most limit bytes, never inside a UTF-8 sequence, with up to three dots when cut.
	std::string shortened(std::string text, std::size_t limit);
	choice_list restart_choices(std::uint32_t current, const std::array<bool, 7>& available);
	// Restart Settings' Dummy Direction: Front leaves the dummy as the Restart Position places it, and
	// Back starts it back-turned. A standing fighter never turns by itself, so it stays that way until something turns it.
	choice_list direction_choices(bool back);
	// Restart Settings' Switch Positions.
	choice_list switch_choices(bool switched);
	// Input Delay Frames: Not Set, then 1 to max_input_delay frames.
	choice_list input_delay_choices(std::uint32_t frames);
	choice_list movement_choices(pbd::practice::movement::preset current,
		std::optional<std::uint32_t> dummy_row, const char* neutral_help);
	// Offense's Movement Technique: what the dummy does on its own, the techniques only,
	// in preset order so an option is its preset.
	choice_list technique_choices(pbd::practice::movement::preset current, std::optional<std::uint32_t> dummy_row);
	// Display Settings' choices. `game_input_display_off`: the game's Game Input Display reads Off, so Hide would leave no
	// input guide at all; Hide's help then names the Offense row that turns the stock display on.
	choice_list display_choices(std::uint32_t row, const display_settings& displays, bool game_input_display_off = false);
} // namespace pbd::practice::menu
