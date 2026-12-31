#pragma once

#include "pbd_overlay_canvas.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"

namespace rsx::overlays::pbd_ui::costume
{
	// Returns null for a missing or undecodable picture, including a cached failure.
	const image_info* thumbnail(const pbd::costume_select::card& card);
	// Makes the panel's gradients and packs its caption font, so the first open panel does not.
	void prepare();
	// The costume panel of the character select, and the prompts under it.
	void draw(layer& out, const atlas_ref& atlas, const fonts& type, const pbd::costume_panel::snapshot& view);
} // namespace rsx::overlays::pbd_ui::costume
