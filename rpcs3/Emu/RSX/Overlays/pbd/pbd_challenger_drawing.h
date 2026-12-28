#pragma once

// A NEW CHALLENGER over Practice while the launcher searches (and Quick Match's automatic join): the title picture from setup
// over the dimmed fight, no band; the challenger as a card (the fighter's caption, the outlined name, the rank plate); the
// two choices as name-plate rows with the accept clock on the default; the small gold Placement Match pill under them when
// joining counts toward the player's placement; the focused choice's line; the prompts with the pad's glyphs.

#include "pbd_overlay_canvas.h"
#include "Emu/PBD/core/display/pbd_game_overlay_model.h"

namespace rsx::overlays::pbd_ui
{
	void draw_challenger(compiled_resource& compiled, const pbd::game_overlay::snapshot& panel, const atlas_ref& atlas);
} // namespace rsx::overlays::pbd_ui
