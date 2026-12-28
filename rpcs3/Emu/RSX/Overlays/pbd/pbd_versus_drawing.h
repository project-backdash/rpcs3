#pragma once

// Offline play's Versus over the game's character select (pbd::versus): the button prompts, a panel asking for a controller on
// a side without one, each player's Controller Setup on that player's side in the player's colour, its Check
// Button Input, the menu after each game and the line saying what the select is doing for the players.

#include "pbd_overlay_canvas.h"
#include "Emu/PBD/emulator/match/pbd_versus.h"

#include <array>

namespace rsx::overlays::pbd_ui::versus
{
	// Player 1's red and player 2's blue.
	inline const std::array<color4f, 2> player_color{rgb(0xE3304F), rgb(0x3A7BD5)};

	// `large` is the atlas for the buttons and arrows that are drawn larger than the other glyphs.
	void draw(layer& out, const atlas_ref& atlas, const atlas_ref& large, const fonts& type, const pbd::versus::view& v);
} // namespace rsx::overlays::pbd_ui::versus
