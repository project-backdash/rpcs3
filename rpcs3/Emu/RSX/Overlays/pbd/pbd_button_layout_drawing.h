#pragma once

// In-game Settings > Controls as the launcher's Settings > Controls page: the controller as the
// header strip, the fifteen action rows, then Reset to default and Back as centred commands under a firmer rule, on the
// launcher's darker content surface (pbd::settings_menu::controls_view, controls_rect). The focused row takes the gold
// wash, rule and label, and nothing in it moves.

#include "pbd_overlay_canvas.h"
#include "Emu/PBD/core/display/pbd_settings_layout.h"
#include "Emu/PBD/core/display/pbd_settings_view.h"

#include <array>
#include <string_view>

namespace rsx::overlays::pbd_ui::button_layout
{
	namespace menu = pbd::settings_menu;

	inline constexpr f32 inset = 14.f, icon = 18.f, words_x = inset + icon + 12.f, glyph_h = 18.f;
	// The firmer rules after the four attacks and above the commands.
	inline const color4f firm_rule = rgb(0xE9EEED, .14f);

	// The limbs' colours, 1 to 4: sky, straw, mint and rose.
	inline const std::array<color4f, 4> limb_color{rgb(0x62B8EC), rgb(0xE9D06A), rgb(0x6FD08E), rgb(0xEE86A7)};

	// The limb icon: four dots as a square (1 top left, 2 top right, 3 bottom left, 4 bottom right), the action's limbs lit.
	void limb_icon(layer& out, const atlas_ref& atlas, f32 x, f32 centre, std::string_view action);
	// The buttons that do an action, centred in its cell: the glyphs of the controller in use (an Xbox pad's face buttons in
	// their colours; `large`, the atlas for their size), a little smaller when several would not fit, or a dim dash for none.
	void buttons(layer& out, const atlas_ref& large, const fonts& type, f32 x, f32 w, f32 centre, std::string_view value);
	// Reset to default or Back: a centred command.
	void command(layer& out, const fonts& type, const menu::rect& box, std::string_view label, bool focused);
	// The whole page's panel; `large` is the atlas for the button column's glyphs, drawn at glyph_h.
	void draw(layer& out, const atlas_ref& atlas, const atlas_ref& large, const fonts& type, const menu::view& view, u32 focus);
} // namespace rsx::overlays::pbd_ui::button_layout
