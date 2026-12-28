#pragma once

// The tournament score strip (the launcher's "scoreStrip"): each player's tab hangs from the top of the picture over the length
// of their own life bar, the name in display caps on a deep band warmed by a red field and finished with a silver lip,
// the set score in a crimson block over the bar's inner end; over the timer between them a small crest carries the PBD mark and
// the set's length in gold. The design was drawn over a 1920 x 1080 picture of the game: every number of the strip is in
// `look` in the source file, its positions and sizes in that picture's pixels, scaled to the canvas in one place, and the
// right tab is the left one mirrored. The design's soft drop shadow under each piece is left out (the canvas draws no blur),
// and so are the display face's alternate figures.

#include "pbd_overlay_canvas.h"
#include "Emu/PBD/core/display/pbd_watch_view.h"

namespace rsx::overlays::pbd_ui::score_strip
{
	// Builds the images and packs the faces now, so the strip's first draw does neither on the present thread.
	void preload();

	// A tab's band alone, which covers the game's own title under it.
	void draw_band(layer& out, bool right);
	// The tabs can show scores even when an older replay has no set length for the crest.
	void draw(layer& out, const pbd::watch_view::strip& data);
} // namespace rsx::overlays::pbd_ui::score_strip
