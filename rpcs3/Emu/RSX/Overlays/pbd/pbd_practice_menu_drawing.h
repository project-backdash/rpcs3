#pragma once

#include "pbd_overlay_canvas.h"
#include "Emu/PBD/core/display/pbd_game_overlay_model.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"

namespace rsx::overlays::pbd_ui
{
	// Practice's pause menu; it also publishes where the pointer finds the rows it drew.
	void draw_practice_menu(compiled_resource& compiled, const pbd::game_overlay::snapshot& panel, const pbd::practice::snapshot& practice,
		const fonts& type, const atlas_ref& atlas);
} // namespace rsx::overlays::pbd_ui
