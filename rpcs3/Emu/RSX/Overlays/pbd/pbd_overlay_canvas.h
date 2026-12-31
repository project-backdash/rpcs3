#pragma once

// Batched drawing for the PROJECT BACKDASH overlays (Practice, the lobby panels and the bands over the game). Each layer
// collects quads into a few draw commands: one per colour for plain rectangles, one per font and colour for text, one per
// image and tint for sprites and gradients. The glyph atlas and gradient images are built once per process from data compiled into the executable, so isolated
// Practice profiles need no icon files and the renderer's image cache (keyed by address) never sees a stale pointer.

#include "Emu/RSX/Overlays/overlay_controls.h"
#include "pbd_glyph_atlas.h"
#include "Emu/PBD/core/display/pbd_overlay_fit.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"

#include <array>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rsx::overlays::pbd_ui
{
	// A decoded picture that can be drawn, else null.
	inline const image_info* drawable(const std::unique_ptr<image_info>& image)
	{
		return image && image->w > 0 && image->h > 0 && image->get_data() ? image.get() : nullptr;
	}

	inline color4f rgb(u32 value, f32 alpha = 1.f)
	{
		return {((value >> 16) & 0xff) / 255.f, ((value >> 8) & 0xff) / 255.f, (value & 0xff) / 255.f, alpha};
	}

	inline color4f faded(color4f c, f32 alpha)
	{
		return {c.r, c.g, c.b, c.a * alpha};
	}

	// Palette (the launcher's colour tokens, so in-game panels match it). Runtime constants rather than constexpr: color4f keeps its
	// channels in an anonymous struct inside an anonymous union, which compilers do not all accept in constant evaluation.
	inline const color4f text_1 = rgb(0xE9EEED);
	inline const color4f text_2 = rgb(0xAEBDBD);
	inline const color4f text_3 = rgb(0x8A9C9C);
	inline const color4f white = rgb(0xFFFFFF);
	inline const color4f aqua = rgb(0x8FC3CA);
	inline const color4f gold = rgb(0xF4B63F);
	inline const color4f crimson = rgb(0xE3304F);
	inline const color4f stripe = rgb(0xEB5470);
	inline const color4f edge_dark = rgb(0x5A0E18);
	inline const color4f band_fill = rgb(0x0B0304, .84f);
	inline const color4f hairline = rgb(0xE9EEED, .08f);
	inline const color4f top_edge = rgb(0xE9EEED, .14f);
	inline const color4f row_bar = rgb(0xE9EEED, .04f);
	inline const color4f separator = rgb(0xE9EEED, .18f);

	// Font sizes are points; the overlay rasterises ceil(pt x 4/3) px over the font's ascent+descent (1.2 em for both
	// families), so these give the target em sizes: Barlow 16 / 14 / 15 and PBD Display 20 / 24.
	inline constexpr const char* display_font = "PBDDisplay.otf";
	inline constexpr const char* bold_font = "Barlow-700.ttf";
	inline constexpr const char* label_font = "Barlow-600.ttf";
	inline constexpr const char* body_font = "Barlow-400.ttf";
	inline constexpr int title_pt = 18, timer_pt = 21, label_pt = 14, caption_pt = 13, body_pt = 13;

	struct fonts
	{
		font* title = nullptr;   // PBD Display 20
		font* timer = nullptr;   // PBD Display 24
		font* label = nullptr;   // Barlow 600 16
		font* caption = nullptr; // Barlow 600 14
		font* body = nullptr;    // Barlow 400 15
	};

	// A letter on each page the overlay fonts pack before the first frame: Latin and Latin-1, Latin Extended-A, -B and
	// Additional, Greek, Cyrillic, and the punctuation page with the chat ellipsis and the spectator en dash. Chat and names in
	// these scripts then never pack a page or grow a glyph texture mid-match.
	inline constexpr std::array<char32_t, 7> preloaded_pages{U'A', char32_t{0x141}, char32_t{0x219}, char32_t{0x3B1}, char32_t{0x416},
		char32_t{0x1EA0}, char32_t{0x2026}};

	// Loads the fixed set of sizes and packs their pages now, so the first menu open does not pack glyph atlases on the
	// present thread.
	fonts preload_fonts();

	// Baseline that centres the cap height of text drawn at `scale` on a line centre (cap height is 0.583 of the rasterised
	// pixel size).
	inline f32 baseline(const font* f, f32 centre_y, f32 scale = 1.f)
	{
		return centre_y + f->get_size_px() * .2917f * scale;
	}

	inline f32 text_width(font* f, std::u32string_view text)
	{
		f32 x = 0.f, y = 0.f;
		for (const char32_t c : text)
			f->get_char(c, x, y);
		return x;
	}

	struct gradient_stop
	{
		f32 at;
		u32 color;
		f32 alpha = 1.f;
	};
	// The colours of the two stops around t (0..1), and how far t lies from the first to the second.
	struct gradient_step
	{
		color4f from, to;
		f32 share;
	};
	gradient_step gradient_around(std::span<const gradient_stop> stops, f32 t);
	// The gradient's colour at t, mixed in sRGB values.
	color4f gradient_at(std::span<const gradient_stop> stops, f32 t);

	struct raw_rgba final : image_info_base
	{
		std::vector<u8> pixels;

		raw_rgba(int width, int height)
		{
			w = width;
			h = height;
			channels = 4;
			bpp = 4;
			pixels.resize(static_cast<usz>(width) * height * 4);
		}

		const u8* get_data() const override
		{
			return pixels.data();
		}

		// Fills the image with the gradient along its long axis.
		void gradient(std::initializer_list<gradient_stop> stops);
	};

	struct assets
	{
		raw_rgba panel{1, 256};     // menu panel, dialogs and the feedback panel (tinted .62)
		raw_rgba dropdown{1, 128};  // dropdown option stack
		raw_rgba focus{256, 1};     // crimson focus bar
		raw_rgba glow{1, 16};       // crimson glow ramp, 0 at the top
		raw_rgba scrim{1, 92};      // bottom scrim under the control bar
		raw_rgba ramp{72, 1};       // white 0 -> 1, the 3-slice source for top-centre bands
		raw_rgba gold_wash{256, 1}; // a selected Button Layout row's wash, fading out to the right
		raw_rgba gold_rule{256, 1}; // and the rule under it
		raw_rgba gold_plate{1, 64}; // the chosen row of a menu drawn as the game's name plates
		std::array<std::unique_ptr<image_info>, pbd::glyphs::atlases.size()> atlases{};

		assets();

		static assets& get();
	};

	// Whether a controller's buttons carry the Xbox names; every other family shows the PlayStation plates.
	inline bool xbox_plates(const pbd::controllers::display& pad)
	{
		return pad.family == "xbox" || pad.family == "steamdeck";
	}

	// The atlas drawn for the current output: the smallest one at or above the output scale (canvas units -> pixels).
	struct atlas_ref
	{
		const image_info* image = nullptr;
		const pbd::glyphs::uv* uvs = nullptr;
		bool xbox = false;
		// The controller whose buttons the glyphs show; otherwise the current local controller.
		const pbd::controllers::display* shown = nullptr;

		static atlas_ref pick(f32 output_scale, bool xbox);
	};

	// The size of a layout that spans the canvas, as a part of its size at 16:9: what its glyphs' output scale is multiplied by.
	inline f32 fitted_scale()
	{
		return pbd::overlay_canvas::across(pbd::display_shape::requested(), 0.f).scale;
	}

	int find_sprite(std::string_view name);

	// Token names follow the PlayStation pad ("cross", "l1", "select", "dpad:udlr"); the Xbox family swaps the plates, and with
	// `rings` draws its face buttons as their coloured rings (the Button Layout's).
	int glyph_sprite(std::string_view token, bool xbox, bool rings = false);

	// A corner of a convex shape (layer::polygon), in canvas units.
	struct shape_point
	{
		f32 x = 0.f, y = 0.f;
	};

	class layer
	{
	public:
		// Draw order inside a layer, bottom to top.
		enum bucket : u8
		{
			b_under,
			b_bars,
			b_focus,
			b_lines,
			b_text,
			b_sprites,
			bucket_count
		};

		// What is drawn next is laid out for the whole 1280 x 720 canvas: a 4:3 picture shows it at 3/4 of its size, holding the
		// canvas line `line` in place (pbd_overlay_fit.h). Until then, and after natural(), it is drawn where it says.
		void fit_across(f32 line);
		void natural();
		const pbd::overlay_canvas::fit& placed() const
		{
			return m_fit;
		}

		// One colour over the whole picture, wherever the rest of the layer is placed.
		void shade(bucket b, color4f c);

		void rect(bucket b, color4f c, f32 x, f32 y, f32 w, f32 h);

		void image(bucket b, const image_info_base* img, color4f tint, f32 x0, f32 y0, f32 x1, f32 y1,
			f32 u0 = 0.f, f32 v0 = 0.f, f32 u1 = 1.f, f32 v1 = 1.f, f32 slant = 0.f);

		// A convex shape, its corners in order around it, filled with an image laid over the box x0..x1, y0..y1 (u0..u1 and v0..v1
		// across it), so the shape shows the part of the image under it; no image fills it with the tint alone. The renderer draws
		// every four vertices as a strip of two triangles, so each triangle of the shape's fan is four vertices with the last
		// corner repeated.
		void polygon(bucket b, const image_info_base* img, color4f tint, std::span<const shape_point> corners, f32 x0, f32 y0, f32 x1, f32 y1,
			f32 u0 = 0.f, f32 v0 = 0.f, f32 u1 = 1.f, f32 v1 = 1.f);

		void polygon(bucket b, color4f c, std::span<const shape_point> corners);

		// A sprite at its own size scaled to height h (0 keeps the atlas size). Returns the drawn width.
		f32 sprite(const atlas_ref& atlas, int id, f32 x, f32 y, f32 h = 0.f, color4f tint = white);

		// Draw without measuring the advance a second time.
		void draw_text(font* f, color4f c, f32 x, f32 base, std::u32string_view s, f32 scale = 1.f, f32 slant = 0.f);
		// Text on a baseline; returns the advance.
		f32 text(font* f, color4f c, f32 x, f32 base, std::u32string_view s, f32 scale = 1.f, f32 slant = 0.f);

		// Laid-out text, optionally cut to the canvas rows y0..y1: each glyph quad is clipped at the band's edges with its texture
		// rows and its slanted sides interpolated, so a word can be drawn in horizontal bands of different colours (the notices'
		// chrome headlines).
		void text_quads(font* f, color4f c, f32 x, f32 base, std::span<const vertex> verts, f32 scale, f32 slant, f32 y0 = 0, f32 y1 = 0);

		// Moves the drawing onto the part of the canvas the picture shows, whose left edge is an overlay's x 0.
		void flush(compiled_resource& out);

	private:
		pbd::overlay_canvas::fit m_fit{};
		std::array<std::vector<compiled_resource::command>, bucket_count> m_buckets{};

		compiled_resource::command& find(bucket b, u8 texture, const void* external, font* f, color4f c);
		// Places the vertices from `first` on.
		void place(compiled_resource::command& cmd, usz first) const;

		static void push(compiled_resource::command& cmd, f32 x0, f32 y0, f32 x1, f32 y1, f32 u0, f32 v0, f32 u1, f32 v1);
	};

} // namespace rsx::overlays::pbd_ui
