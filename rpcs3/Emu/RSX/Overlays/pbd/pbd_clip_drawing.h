#pragma once

#include "pbd_overlay_canvas.h"
#include "Emu/PBD/core/display/pbd_clip_hud.h"

// The clip keys in the pause menus' control bar and the clip toast under the timer (pbd_clip_hud.h).

namespace rsx::overlays::pbd_ui
{
	namespace clip_hud = pbd::clips::hud;

	// The clip keys at the right end of a pause menu's control bar: a thin separator, then "<keys> Save clip" and "<keys>
	// Record", labelled quieter than the menu's own prompts. The keyboard keys always show, and the pad's clip button joins them
	// while a pad that has one is in use. Returns where the menu's prompts stop: short of the separator, or the bar's right edge
	// when nothing shows.
	f32 clip_legend(layer& out, const atlas_ref& atlas, const fonts& type, const clip_hud::legend& legend);

	// The clip toast in the Practice toast's slot, centred under the timer (y 156..190, or under a watcher's turn band
	// clip_hud::turn_drop lower), clear of the life bars, names, plates and combo counters, with 12 units of room on either
	// side of the content. The title in the display face, then
	// after a thin separator the clip's length, the recording's length, or the keys that stop the recording on the device in
	// use, whose dot blinks before the title.
	void clip_toast(layer& out, const atlas_ref& atlas, const fonts& type, const clip_hud::toast& toast, const clip_hud::legend& legend,
		const clip_hud::frame& at);
} // namespace rsx::overlays::pbd_ui
