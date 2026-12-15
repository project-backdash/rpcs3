#pragma once

// The tournament score strip (the launcher's "scoreStrip"): each player's tab hangs from the top of the picture over the inner
// half of their own life bar, the name in display caps on a deep band warmed by a red field and finished with a silver lip,
// the set score in a crimson block over the bar's inner end; over the timer between them a small crest carries the PBD mark and
// the set's length in gold. The design was drawn over a 1920 x 1080 picture of the game: every number of the strip is in
// `look`, its positions and sizes in that picture's pixels, scaled to the canvas in one place, and the right tab is the left
// one mirrored. The design's soft drop shadow under each piece is left out (the canvas draws no blur), and so are the display
// face's alternate figures.

#include "overlay_pbd_notices.h"
#include "Emu/PBD/core/display/pbd_watch_view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace rsx::overlays::pbd::score_strip
{
	// An image's resolution, wide by deep.
	struct texels
	{
		int w, h;
	};

	// The design, in pixels of its 1920 x 1080 picture. The tab is the left player's.
	struct look
	{
		static constexpr f32 to_canvas = 1280.f / 1920.f;
		// The right tab is the left one mirrored, x -> mirror - x: about the middle of the gap between the two life bars.
		static constexpr f32 mirror = 1922.f;

		// The tab, x 250..864 and 56 deep: its foot spans most of the life bar, so a full name fits; its inner edge drops in line with the
		// bar's inner end and its outer edge leans 1:2. A deep fill runs down it under a red field: an ellipse centred at 86 %
		// across its top edge, 62 % of the tab wide and 140 % of it deep.
		static constexpr std::array<shape_point, 4> band{{{250.f, 0.f}, {864.f, 0.f}, {864.f, 56.f}, {278.f, 56.f}}};
		static constexpr std::array<raw_rgba::stop, 3> band_fill{{{0.f, 0x18070A, .95f}, {.62f, 0x0B0304, .95f}, {1.f, 0x060102, .96f}}};
		static constexpr std::array<raw_rgba::stop, 3> band_glow{{{0.f, 0x5A0E18, .95f}, {.48f, 0x2F0810, .55f}, {1.f, 0x140608, 0.f}}};
		static constexpr f32 band_glow_u = .86f, band_glow_v = 0.f, band_glow_width = .62f, band_glow_depth = 1.4f;

		// The silver lip along the foot, the bars' chrome rim, brightening toward the score.
		static constexpr std::array<shape_point, 4> lip{{{277.f, 54.f}, {809.f, 54.f}, {809.f, 56.f}, {277.f, 56.f}}};
		static constexpr std::array<raw_rgba::stop, 3> lip_fill{{{0.f, 0xE9EEED, 0.f}, {.55f, 0xE9EEED, .28f}, {1.f, 0xE9EEED, .7f}}};

		// The crimson score block over the bar's inner end: its outer edge parallel to the tab's, its timer-side foot corner cut 8.
		// Its foot catches the lip's light a shade warmer, and a dark seam parts it from the band.
		static constexpr std::array<shape_point, 5> score{{{780.f, 0.f}, {864.f, 0.f}, {864.f, 48.f}, {856.f, 56.f}, {808.f, 56.f}}};
		static constexpr std::array<raw_rgba::stop, 3> score_fill{{{0.f, 0xF0506C, 1.f}, {.46f, 0xE3304F, 1.f}, {1.f, 0xBE213D, 1.f}}};
		static constexpr std::array<shape_point, 4> score_foot{{{807.f, 54.f}, {858.f, 54.f}, {856.f, 56.f}, {808.f, 56.f}}};
		static constexpr u32 score_foot_rgb = 0xFF96A8;
		static constexpr f32 score_foot_alpha = .75f;
		static constexpr std::array<shape_point, 4> seam{{{778.f, 0.f}, {781.f, 0.f}, {809.f, 56.f}, {806.f, 56.f}}};
		static constexpr u32 seam_rgb = 0x060102;
		static constexpr f32 seam_alpha = .9f;

		// The name: the display face at em 28 in upper case, tracked 0.12 em, ending at the seam, cut with an ellipsis past 496 so
		// it keeps clear of the tab's leaning edge. The figure: the display face at em 40, centred in the block. Both have their
		// caps' middle on line_y, as the design places them, and a hard shadow straight down.
		static constexpr f32 name_end = 778.f, name_room = 496.f, name_em = 28.f, name_tracking = .12f;
		static constexpr u32 name_rgb = 0xE9EEED;
		static constexpr f32 name_shadow_y = 1.5f, name_shadow_alpha = .8f;
		static constexpr f32 figure_x = 829.f, figure_em = 40.f;
		static constexpr u32 figure_rgb = 0xFFFFFF, figure_shadow_rgb = 0x5A0A18;
		static constexpr f32 figure_shadow_y = 2.f, figure_shadow_alpha = .75f;
		static constexpr f32 line_y = 27.75f;

		// The crest over the timer: 112 wide and 48 deep, centred on the picture, its lower corners cut 12. A silver rim
		// brightening downward around a deep face with a red glow from the middle of its top: an ellipse 80 % of the face wide
		// and 90 % of it deep.
		static constexpr std::array<shape_point, 6> rim{{{904.f, 0.f}, {1016.f, 0.f}, {1016.f, 36.f}, {1004.f, 48.f}, {916.f, 48.f}, {904.f, 36.f}}};
		static constexpr std::array<raw_rgba::stop, 2> rim_fill{{{0.f, 0xE9EEED, .1f}, {1.f, 0xE9EEED, .42f}}};
		static constexpr std::array<shape_point, 6> face{{{905.5f, 0.f}, {1014.5f, 0.f}, {1014.5f, 35.4f}, {1003.1f, 46.5f}, {916.9f, 46.5f}, {905.5f, 35.4f}}};
		static constexpr std::array<raw_rgba::stop, 2> face_fill{{{0.f, 0x140608, .96f}, {1.f, 0x080203, .97f}}};
		static constexpr std::array<raw_rgba::stop, 3> face_glow{{{0.f, 0x470B15, .9f}, {.6f, 0x1D0609, .5f}, {1.f, 0x140608, 0.f}}};
		static constexpr f32 face_glow_u = .5f, face_glow_v = 0.f, face_glow_width = .8f, face_glow_depth = .9f;

		// The PBD mark, 73.799 x 24 of its own units drawn 56 wide at (932, 7): a white arrow either side of a crimson one, each
		// arrow a head and a shaft (the outline cut into convex pieces); the second white arrow is the first moved right.
		static constexpr f32 mark_x = 932.f, mark_y = 7.f, mark_unit = 56.f / 73.799f, mark_second_arrow = 49.799f;
		static constexpr std::array<shape_point, 5> arrow_head{{{0.f, 12.f}, {12.f, 0.f}, {13.f, 0.f}, {13.f, 24.f}, {12.f, 24.f}}};
		static constexpr std::array<shape_point, 4> arrow_shaft{{{13.f, 8.f}, {24.f, 8.f}, {24.f, 16.f}, {13.f, 16.f}}};
		static constexpr std::array<shape_point, 5> cross_head{{{27.f, 21.8995f}, {27.f, 4.9289f}, {27.7071f, 4.2218f}, {44.6777f, 21.1924f}, {43.9706f, 21.8995f}}};
		static constexpr std::array<shape_point, 4> cross_shaft{{{33.364f, 9.8787f}, {41.1421f, 2.1005f}, {46.799f, 7.7574f}, {39.0208f, 15.5355f}}};
		static constexpr u32 arrow_rgb = 0xE9EEED, cross_rgb = 0xE3304F;

		// "FIRST TO n" under the mark: Barlow 700 at em 13, tracked 0.2 em, in gold, centred on the crest with its caps' middle on
		// label_y, as the design places it; a label wider than label_room is scaled down to it.
		static constexpr const char* label_font = "Barlow-700.ttf";
		static constexpr int label_pt = 10;
		static constexpr f32 label_x = 960.f, label_y = 34.5f, label_em = 13.f, label_tracking = .2f, label_room = 96.f;
		static constexpr u32 label_rgb = 0xF4B63F;

		// The images the gradients are painted into, each laid over its shape's bounding box: one running a single way needs
		// one texel across it.
		static constexpr texels band_texels{128, 32}, lip_texels{128, 1}, score_texels{1, 64}, rim_texels{1, 48}, face_texels{64, 32};
	};

	// A gradient's colour at t (0..1), mixed with premultiplied alpha as the design's gradients are, so a stop fading to
	// nothing keeps its own hue.
	template <usz N>
	color4f sample(const std::array<raw_rgba::stop, N>& stops, f32 t)
	{
		usz k = 0;
		while (k + 2 < N && t > stops[k + 1].at)
			k++;
		const auto& a = stops[k];
		const auto& b = stops[std::min(k + 1, N - 1)];
		const f32 width = b.at - a.at;
		const f32 f = width > 0.f ? std::clamp((t - a.at) / width, 0.f, 1.f) : 0.f;
		const color4f ca = rgb(a.color, a.alpha), cb = rgb(b.color, b.alpha);
		const f32 alpha = ca.a + (cb.a - ca.a) * f;
		if (alpha <= 0.f)
			return {0.f, 0.f, 0.f, 0.f};
		const auto mix = [&](f32 from, f32 to)
		{
			return (from * ca.a + (to * cb.a - from * ca.a) * f) / alpha;
		};
		return {mix(ca.r, cb.r), mix(ca.g, cb.g), mix(ca.b, cb.b), alpha};
	}

	// An elliptical gradient centred at (cu, cv), its edge `width` and `depth` from the centre (all as parts of the image).
	template <usz N>
	color4f glow(const std::array<raw_rgba::stop, N>& stops, f32 u, f32 v, f32 cu, f32 cv, f32 width, f32 depth)
	{
		const f32 du = (u - cu) / width, dv = (v - cv) / depth;
		return sample(stops, std::sqrt(du * du + dv * dv));
	}

	// One colour over another, straight alpha in and out.
	inline color4f over(color4f top, color4f under)
	{
		const f32 alpha = top.a + under.a * (1.f - top.a);
		if (alpha <= 0.f)
			return {0.f, 0.f, 0.f, 0.f};
		const auto mix = [&](f32 upper, f32 lower)
		{
			return (upper * top.a + lower * under.a * (1.f - top.a)) / alpha;
		};
		return {mix(top.r, under.r), mix(top.g, under.g), mix(top.b, under.b), alpha};
	}

	// Fills an image from the colour at each texel's centre, u and v running 0..1 across it.
	inline void paint(raw_rgba& img, auto&& colour)
	{
		const auto byte = [](f32 value)
		{
			return static_cast<u8>(std::clamp(value, 0.f, 1.f) * 255.f + .5f);
		};
		for (int y = 0; y < img.h; ++y)
			for (int x = 0; x < img.w; ++x)
			{
				const color4f c = colour((static_cast<f32>(x) + .5f) / static_cast<f32>(img.w), (static_cast<f32>(y) + .5f) / static_cast<f32>(img.h));
				u8* p = img.pixels.data() + (static_cast<usz>(y) * static_cast<usz>(img.w) + static_cast<usz>(x)) * 4;
				p[0] = byte(c.r);
				p[1] = byte(c.g);
				p[2] = byte(c.b);
				p[3] = byte(c.a);
			}
		img.dirty = true;
	}

	// The strip's images, built once from the look. Each is laid over its shape's bounding box.
	struct art
	{
		raw_rgba band{look::band_texels.w, look::band_texels.h};
		raw_rgba lip{look::lip_texels.w, look::lip_texels.h};
		raw_rgba score{look::score_texels.w, look::score_texels.h};
		raw_rgba rim{look::rim_texels.w, look::rim_texels.h};
		raw_rgba face{look::face_texels.w, look::face_texels.h};
		art()
		{
			paint(band, [](f32 u, f32 v)
				{
					return over(glow(look::band_glow, u, v, look::band_glow_u, look::band_glow_v, look::band_glow_width, look::band_glow_depth), sample(look::band_fill, v));
				});
			paint(lip, [](f32 u, f32)
				{
					return sample(look::lip_fill, u);
				});
			paint(score, [](f32, f32 v)
				{
					return sample(look::score_fill, v);
				});
			paint(rim, [](f32, f32 v)
				{
					return sample(look::rim_fill, v);
				});
			paint(face, [](f32 u, f32 v)
				{
					return over(glow(look::face_glow, u, v, look::face_glow_u, look::face_glow_v, look::face_glow_width, look::face_glow_depth), sample(look::face_fill, v));
				});
		}
		static const art& get()
		{
			// Process lifetime: the renderer caches images by address.
			static const art* instance = new art();
			return *instance;
		}
	};

	// The faces: the notices' display sizes for the names and the figures (drawn at 1080 lines, the design's em 28 and em 40 are
	// close to each face's own size) and Barlow 700 for the crest's label. A face that is not bundled leaves its words out rather
	// than draw them in a system face.
	struct faces
	{
		font* name = nullptr;
		font* figure = nullptr;
		font* label = nullptr;
	};
	inline const faces& type()
	{
		static const faces value = []
		{
			faces out;
			out.name = notices::type().name;
			out.figure = notices::type().chrome;
			if (notices::bundled(look::label_font))
			{
				out.label = fontmgr::get(look::label_font, look::label_pt);
				f32 x = 0.f, y = 0.f;
				out.label->get_char(U'A', x, y);
			}
			return out;
		}();
		return value;
	}

	// A point of the design on the canvas; on the right tab, mirrored.
	inline shape_point placed(shape_point p, bool right)
	{
		return {(right ? look::mirror - p.x : p.x) * look::to_canvas, p.y * look::to_canvas};
	}
	template <usz N>
	std::array<shape_point, N> placed(const std::array<shape_point, N>& shape, bool right)
	{
		std::array<shape_point, N> out{};
		for (usz i = 0; i < N; ++i)
			out[i] = placed(shape[i], right);
		return out;
	}

	// A shape of the design filled with its image over the shape's bounding box, mirrored with it on the right tab.
	template <usz N>
	void fill(layer& out, layer::bucket b, const raw_rgba& img, const std::array<shape_point, N>& shape, bool right)
	{
		const auto at = placed(shape, right);
		f32 x0 = at[0].x, y0 = at[0].y, x1 = at[0].x, y1 = at[0].y;
		for (const auto& p : at)
		{
			x0 = std::min(x0, p.x);
			y0 = std::min(y0, p.y);
			x1 = std::max(x1, p.x);
			y1 = std::max(y1, p.y);
		}
		out.polygon(b, &img, white, at, x0, y0, x1, y1, right ? 1.f : 0.f, 0.f, right ? 0.f : 1.f, 1.f);
	}

	// A shape of the design in one colour.
	template <usz N>
	void fill(layer& out, layer::bucket b, color4f ink, const std::array<shape_point, N>& shape, bool right)
	{
		const auto at = placed(shape, right);
		out.polygon(b, ink, at);
	}

	// A piece of the mark in the design's pixels, moved dx of its own units right.
	template <usz N>
	std::array<shape_point, N> mark_piece(const std::array<shape_point, N>& shape, f32 dx)
	{
		std::array<shape_point, N> out{};
		for (usz i = 0; i < N; ++i)
			out[i] = {look::mark_x + (shape[i].x + dx) * look::mark_unit, look::mark_y + shape[i].y * look::mark_unit};
		return out;
	}

	// A player's name, upper case and tracked, ending at the seam (starting there on the right tab).
	inline void name(layer& out, const std::string& who, bool right)
	{
		font* f = type().name;
		const auto text = utf8_to_u32string(::pbd::set_notices::upper(who));
		if (!f || text.empty())
			return;
		const f32 scale = notices::scale_for(f, look::name_em * look::to_canvas);
		// fit_text measures without the tracking: taking the whole name's tracking off the room keeps a name that fits whole, and a
		// cut one (fewer letters, so less tracking) inside the room.
		const f32 space = look::name_tracking * notices::em_of(f) * scale, room = look::name_room * look::to_canvas;
		const auto shown = fit_text(f, text, std::max(0.f, (room - space * static_cast<f32>(text.size() - 1)) / scale));
		const f32 x = (right ? look::mirror - look::name_end : look::name_end) * look::to_canvas, y = look::line_y * look::to_canvas;
		const auto side = right ? notices::align::left : notices::align::right;
		notices::tracked(&out, f, rgb(0x000000, look::name_shadow_alpha), x, y + look::name_shadow_y * look::to_canvas, shown, scale, look::name_tracking, side);
		notices::tracked(&out, f, rgb(look::name_rgb), x, y, shown, scale, look::name_tracking, side);
	}

	// A player's games won, centred in the score block.
	inline void figure(layer& out, u32 won, bool right)
	{
		font* f = type().figure;
		if (!f)
			return;
		const auto text = utf8_to_u32string(std::to_string(won));
		const f32 scale = notices::scale_for(f, look::figure_em * look::to_canvas);
		const f32 x = (right ? look::mirror - look::figure_x : look::figure_x) * look::to_canvas, y = look::line_y * look::to_canvas;
		notices::tracked(&out, f, rgb(look::figure_shadow_rgb, look::figure_shadow_alpha), x, y + look::figure_shadow_y * look::to_canvas, text, scale, 0.f,
			notices::align::centre);
		notices::tracked(&out, f, rgb(look::figure_rgb), x, y, text, scale, 0.f, notices::align::centre);
	}

	// The crest: the rim, the face, the mark and the set's length (none without one).
	inline void crest(layer& out, u32 first_to)
	{
		const auto& images = art::get();
		fill(out, layer::b_under, images.rim, look::rim, false);
		fill(out, layer::b_bars, images.face, look::face, false);
		for (const f32 dx : {0.f, look::mark_second_arrow})
		{
			fill(out, layer::b_lines, rgb(look::arrow_rgb), mark_piece(look::arrow_head, dx), false);
			fill(out, layer::b_lines, rgb(look::arrow_rgb), mark_piece(look::arrow_shaft, dx), false);
		}
		fill(out, layer::b_lines, rgb(look::cross_rgb), mark_piece(look::cross_head, 0.f), false);
		fill(out, layer::b_lines, rgb(look::cross_rgb), mark_piece(look::cross_shaft, 0.f), false);
		font* f = type().label;
		if (!f || !first_to)
			return;
		const auto words = utf8_to_u32string("FIRST TO " + std::to_string(first_to));
		f32 scale = notices::scale_for(f, look::label_em * look::to_canvas);
		const f32 width = notices::tracked(nullptr, f, rgb(look::label_rgb), 0.f, 0.f, words, scale, look::label_tracking), room = look::label_room * look::to_canvas;
		if (width > room)
			scale *= room / width;
		notices::tracked(&out, f, rgb(look::label_rgb), look::label_x * look::to_canvas, look::label_y * look::to_canvas, words, scale, look::label_tracking,
			notices::align::centre);
	}

	// Builds the images and packs the faces now, so the strip's first draw does neither on the present thread.
	inline void preload()
	{
		art::get();
		type();
	}

	// The tabs can show scores even when an older replay has no set length for the crest.
	inline void draw(layer& out, const ::pbd::watch_view::strip& data)
	{
		if (!data.drawn())
			return;
		const auto& images = art::get();
		for (const bool right : {false, true})
		{
			fill(out, layer::b_under, images.band, look::band, right);
			fill(out, layer::b_bars, images.lip, look::lip, right);
			if (data.scored())
			{
				fill(out, layer::b_bars, images.score, look::score, right);
				fill(out, layer::b_lines, rgb(look::score_foot_rgb, look::score_foot_alpha), look::score_foot, right);
				fill(out, layer::b_lines, rgb(look::seam_rgb, look::seam_alpha), look::seam, right);
			}
			name(out, right ? data.right_name : data.left_name, right);
			if (data.scored())
				figure(out, right ? data.right_score : data.left_score, right);
		}
		crest(out, data.first_to.value_or(0));
	}
} // namespace rsx::overlays::pbd::score_strip
