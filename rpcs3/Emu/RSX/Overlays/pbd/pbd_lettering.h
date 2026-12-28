#pragma once

// Lettering baked into an image: words set once in a bundled face with the look the glyph atlas cannot give (a slant, wider
// and thicker letters, a thick outline, a soft shadow or glow, a run in a second colour), rasterised with stb_truetype at
// twice the canvas scale so they stay sharp at 1080p and 1440p. The notices letter their pictures this way (the placement
// plate's "Placing 2/5", the gold pill's "Placement Match", the stake words) in a heavier, wider slant than the face draws.
// Each baked image is kept for the process: the renderer caches images by address, and the set of words is small and
// bounded.

#include "pbd_overlay_canvas.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rsx::overlays::pbd_ui::lettering
{
	// A bundled face from the executable's fonts folder, read once; never a system face.
	struct face;
	const face& bundled_face(const std::string& file);

	// A run of words in one colour, `lead` canvas units after the run before it.
	struct run
	{
		std::u32string text;
		u32 rgb = 0xFFFFFF;
		f32 alpha = 1.f;
		f32 lead = 0.f;
	};

	// The look, in canvas units: the em size, the slant (x per unit of height above the baseline), the tracking (em), the
	// letters widened (`widen` times as wide) and thickened (grown by `embolden`), a black outline around them, a soft shadow offset
	// from them and a glow around them (the letters grown by `glow_spread`, then blurred by `glow_blur`). Widening and thickening
	// make the bundled grotesk read as the heavy, wide italic the game letters its plates with.
	struct style
	{
		f32 em = 20.f, slant = 0.f, tracking = 0.f;
		f32 widen = 1.f, embolden = 0.f;
		f32 outline = 0.f;
		f32 shadow_dx = 0.f, shadow_dy = 0.f, shadow_blur = 0.f, shadow_alpha = 0.f;
		u32 shadow_rgb = 0x000000;
		f32 glow_spread = 0.f, glow_blur = 0.f, glow_alpha = 0.f;
		u32 glow_rgb = 0x000000;
	};

	// A baked image and where its letters sit, in canvas units from the image's top-left: the pen's start, the baseline and the
	// capitals' top, and the advance of the words.
	struct baked
	{
		std::unique_ptr<raw_rgba> image;
		f32 width = 0.f, height = 0.f, origin_x = 0.f, baseline = 0.f, cap_top = 0.f, advance = 0.f;
	};

	// Sets `runs` in `f` with `look`. Null when the face did not load or the words are empty.
	baked bake(const face& f, const std::vector<run>& runs, const style& look);
	// The baked images by key, kept for the process; built on first use.
	const baked& cached(const std::string& key, const std::function<baked()>& make);
	// Draws a baked image with its capitals centred on (centre_x, centre_y); returns false when there is none.
	bool draw_centred(layer& out, const baked& words, f32 centre_x, f32 centre_y, f32 scale = 1.f, f32 alpha = 1.f);
} // namespace rsx::overlays::pbd_ui::lettering
