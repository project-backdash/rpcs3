#include "stdafx.h"
#include "pbd_lettering.h"
#include "Utilities/File.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <utility>

namespace rsx::overlays::pbd_ui::lettering
{
	// Canvas units to image pixels.
	static constexpr f32 bake_scale = 2.f;

	struct face
	{
		std::vector<u8> bytes;
		stbtt_fontinfo info{};
		bool ok = false;
	};
	const face& bundled_face(const std::string& file)
	{
		static std::mutex mutex;
		static std::map<std::string, std::unique_ptr<face>> faces;
		std::lock_guard lock(mutex);
		auto& slot = faces[file];
		if (!slot)
		{
			slot = std::make_unique<face>();
			fs::file f(fs::get_executable_dir() + "/fonts/" + file, fs::read + fs::isfile);
			if (f)
				slot->bytes = f.to_vector<u8>();
			slot->ok = !slot->bytes.empty() &&
			           stbtt_InitFont(&slot->info, slot->bytes.data(), stbtt_GetFontOffsetForIndex(slot->bytes.data(), 0)) != 0;
		}
		return *slot;
	}

	namespace
	{
		// A separable box blur of radius r, run twice (close to a Gaussian).
		void blur(std::vector<f32>& values, int w, int h, int r)
		{
			if (r <= 0)
				return;
			std::vector<f32> tmp(values.size());
			for (int pass = 0; pass < 2; ++pass)
			{
				for (int y = 0; y < h; ++y)
					for (int x = 0; x < w; ++x)
					{
						f32 sum = 0.f;
						for (int k = -r; k <= r; ++k)
							sum += values[static_cast<usz>(y) * w + std::clamp(x + k, 0, w - 1)];
						tmp[static_cast<usz>(y) * w + x] = sum / static_cast<f32>(2 * r + 1);
					}
				for (int y = 0; y < h; ++y)
					for (int x = 0; x < w; ++x)
					{
						f32 sum = 0.f;
						for (int k = -r; k <= r; ++k)
							sum += tmp[static_cast<usz>(std::clamp(y + k, 0, h - 1)) * w + x];
						values[static_cast<usz>(y) * w + x] = sum / static_cast<f32>(2 * r + 1);
					}
			}
		}

		// The letters thickened by a disc of radius r, each grown pixel taking the run of the letter it grew from, so a run in
		// a second colour keeps its colour to its new edge.
		void thicken(std::vector<f32>& cover, std::vector<u8>& owner, int w, int h, f32 r)
		{
			if (r <= 0.f)
				return;
			std::vector<f32> grown(cover.size(), 0.f);
			std::vector<u8> grown_owner(owner.size(), 0);
			const int reach = static_cast<int>(std::ceil(r));
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
				{
					f32 best = 0.f;
					u8 from = owner[static_cast<usz>(y) * w + x];
					for (int dy = -reach; dy <= reach && best < 1.f; ++dy)
					{
						const int sy = y + dy;
						if (sy < 0 || sy >= h)
							continue;
						for (int dx = -reach; dx <= reach; ++dx)
						{
							const int sx = x + dx;
							if (sx < 0 || sx >= w)
								continue;
							const f32 d = std::sqrt(static_cast<f32>(dx * dx + dy * dy));
							const usz at = static_cast<usz>(sy) * w + sx;
							const f32 value = cover[at] * std::clamp(r + .5f - d, 0.f, 1.f);
							if (value > best)
							{
								best = value;
								from = owner[at];
							}
						}
					}
					grown[static_cast<usz>(y) * w + x] = best;
					grown_owner[static_cast<usz>(y) * w + x] = from;
				}
			cover = std::move(grown);
			owner = std::move(grown_owner);
		}

		// The letters grown by a disc of radius r (in pixels, fractional edges soft).
		std::vector<f32> dilate(std::vector<f32> cover, int w, int h, f32 r)
		{
			std::vector<u8> owner(cover.size(), 0);
			thicken(cover, owner, w, h, r);
			return cover;
		}

		// A face at the size it is set in, in pixels.
		struct set_face
		{
			const stbtt_fontinfo* info;
			f32 px, scale, scale_x;
			f32 ascent, descent, cap;
		};
		set_face size_face(const face& f, const style& look)
		{
			const f32 px = look.em * bake_scale;
			const f32 scale = stbtt_ScaleForMappingEmToPixels(&f.info, px);
			int ascent = 0, descent = 0, gap = 0;
			stbtt_GetFontVMetrics(&f.info, &ascent, &descent, &gap);
			int cap_x0 = 0, cap_y0 = 0, cap_x1 = 0, cap_y1 = 0;
			stbtt_GetCodepointBox(&f.info, 'H', &cap_x0, &cap_y0, &cap_x1, &cap_y1);
			return {&f.info, px, scale, scale * std::max(.5f, look.widen), ascent * scale, -descent * scale, cap_y1 * scale};
		}

		struct placed
		{
			char32_t c;
			f32 x;
			usz run;
		};
		// The pen position of every letter; `pen` ends after the last one.
		std::vector<placed> place_letters(const set_face& f, const std::vector<run>& runs, const style& look, f32& pen)
		{
			std::vector<placed> letters;
			char32_t previous = 0;
			for (usz r = 0; r < runs.size(); ++r)
			{
				if (!letters.empty())
					pen += runs[r].lead * bake_scale;
				for (const char32_t c : runs[r].text)
				{
					if (previous)
						pen += stbtt_GetCodepointKernAdvance(f.info, static_cast<int>(previous), static_cast<int>(c)) * f.scale_x;
					letters.push_back({c, pen, r});
					int advance = 0, bearing = 0;
					stbtt_GetCodepointHMetrics(f.info, static_cast<int>(c), &advance, &bearing);
					pen += advance * f.scale_x + look.tracking * f.px;
					previous = c;
				}
			}
			return letters;
		}

		// How much of each pixel the letters cover, and the run of the letter that covers it.
		struct coverage
		{
			int w, h;
			std::vector<f32> cover;
			std::vector<u8> owner;
			coverage(int width, int height) : w(width), h(height), cover(static_cast<usz>(w) * h, 0.f), owner(static_cast<usz>(w) * h, 0) {}
		};
		// `start`: the first letter's pen position; `base`: the baseline.
		void draw_letters(coverage& out, const set_face& f, const std::vector<placed>& letters, f32 start, f32 base, f32 slant)
		{
			std::vector<u8> glyph;
			for (const auto& letter : letters)
			{
				const f32 x = start + letter.x;
				const f32 shift = x - std::floor(x);
				int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
				stbtt_GetCodepointBitmapBoxSubpixel(f.info, static_cast<int>(letter.c), f.scale_x, f.scale, shift, 0.f, &x0, &y0, &x1, &y1);
				const int gw = x1 - x0, gh = y1 - y0;
				if (gw <= 0 || gh <= 0)
					continue;
				glyph.assign(static_cast<usz>(gw) * gh, 0);
				stbtt_MakeCodepointBitmapSubpixel(f.info, glyph.data(), gw, gh, gw, f.scale_x, f.scale, shift, 0.f, static_cast<int>(letter.c));
				for (int gy = 0; gy < gh; ++gy)
				{
					const f32 y = base + static_cast<f32>(y0 + gy);
					const int row = static_cast<int>(y);
					if (row < 0 || row >= out.h)
						continue;
					// The slant shears each row by its height above the baseline, spread over two pixels.
					const f32 lean = (base - y - .5f) * slant;
					const f32 left = std::floor(x) + static_cast<f32>(x0) + lean;
					const int whole = static_cast<int>(std::floor(left));
					const f32 frac = left - static_cast<f32>(whole);
					for (int gx = 0; gx < gw; ++gx)
					{
						const f32 value = glyph[static_cast<usz>(gy) * gw + gx] / 255.f;
						if (value <= 0.f)
							continue;
						for (int k = 0; k < 2; ++k)
						{
							const int column = whole + gx + k;
							if (column < 0 || column >= out.w)
								continue;
							const f32 part = value * (k ? frac : 1.f - frac);
							const usz at = static_cast<usz>(row) * out.w + column;
							if (part > 0.f)
								out.owner[at] = static_cast<u8>(letter.run);
							out.cover[at] = std::min(1.f, out.cover[at] + part);
						}
					}
				}
			}
		}

		// The glow around the letters; empty when the look has none.
		std::vector<f32> glow_of(const coverage& letters, const style& look)
		{
			if ((look.glow_spread <= 0.f && look.glow_blur <= 0.f) || look.glow_alpha <= 0.f)
				return {};
			auto glow = dilate(letters.cover, letters.w, letters.h, look.glow_spread * bake_scale);
			blur(glow, letters.w, letters.h, static_cast<int>(std::round(look.glow_blur * bake_scale)));
			return glow;
		}

		// The shadow the outlined letters throw; empty when the look has none.
		std::vector<f32> shadow_of(const std::vector<f32>& outline, int w, int h, const style& look)
		{
			if (look.shadow_alpha <= 0.f)
				return {};
			std::vector<f32> shadow(outline.size(), 0.f);
			const int dx = static_cast<int>(std::round(look.shadow_dx * bake_scale)), dy = static_cast<int>(std::round(look.shadow_dy * bake_scale));
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
				{
					const int sx = x - dx, sy = y - dy;
					if (sx >= 0 && sx < w && sy >= 0 && sy < h)
						shadow[static_cast<usz>(y) * w + x] = outline[static_cast<usz>(sy) * w + sx];
				}
			blur(shadow, w, h, static_cast<int>(std::round(look.shadow_blur * bake_scale)));
			return shadow;
		}

		// Bottom to top: the shadow, the glow, the outline, the letters. Straight alpha out.
		std::unique_ptr<raw_rgba> paint(const coverage& letters, const std::vector<run>& runs, const style& look)
		{
			const auto outline = dilate(letters.cover, letters.w, letters.h, look.outline * bake_scale);
			const auto glow = glow_of(letters, look);
			const auto shadow = shadow_of(outline, letters.w, letters.h, look);
			const auto layer_over = [](f32(&dst)[4], color4f src, f32 a)
			{
				if (a <= 0.f)
					return;
				const f32 keep = 1.f - a;
				dst[0] = src.r * a + dst[0] * keep;
				dst[1] = src.g * a + dst[1] * keep;
				dst[2] = src.b * a + dst[2] * keep;
				dst[3] = a + dst[3] * keep;
			};
			auto image = std::make_unique<raw_rgba>(letters.w, letters.h);
			for (usz i = 0; i < letters.cover.size(); ++i)
			{
				f32 px_value[4]{}; // premultiplied
				if (!shadow.empty())
					layer_over(px_value, rgb(look.shadow_rgb), shadow[i] * look.shadow_alpha);
				if (!glow.empty())
					layer_over(px_value, rgb(look.glow_rgb), std::min(1.f, glow[i] * 1.6f) * look.glow_alpha);
				if (look.outline > 0.f)
					layer_over(px_value, rgb(0x000000), outline[i]);
				const auto& ink = runs[letters.owner[i]];
				layer_over(px_value, rgb(ink.rgb), letters.cover[i] * ink.alpha);
				const f32 a = px_value[3];
				u8* p = image->pixels.data() + i * 4;
				for (int c = 0; c < 3; ++c)
					p[c] = static_cast<u8>(std::clamp(a > 0.f ? px_value[c] / a : 0.f, 0.f, 1.f) * 255.f + .5f);
				p[3] = static_cast<u8>(std::clamp(a, 0.f, 1.f) * 255.f + .5f);
			}
			image->dirty = true;
			return image;
		}
	} // namespace

	baked bake(const face& f, const std::vector<run>& runs, const style& look)
	{
		baked out;
		if (!f.ok || runs.empty())
			return out;
		const auto type = size_face(f, look);
		f32 pen = 0.f;
		const auto letters = place_letters(type, runs, look, pen);
		if (letters.empty())
			return out;
		const f32 advance = pen - look.tracking * type.px;
		const f32 slant_room = look.slant * type.ascent;
		const f32 shadow_room = std::max(std::abs(look.shadow_dx), std::abs(look.shadow_dy)) * bake_scale + look.shadow_blur * bake_scale * 2.f;
		const f32 grown = (look.embolden + look.outline) * bake_scale;
		const f32 pad = std::ceil(grown + std::max((look.glow_spread + 2.f * look.glow_blur) * bake_scale, shadow_room) + 2.f);
		const f32 start = pad, base = pad + type.ascent;
		coverage drawn(static_cast<int>(std::ceil(advance + slant_room + 2.f * pad)),
			static_cast<int>(std::ceil(type.ascent + type.descent + 2.f * pad)));
		draw_letters(drawn, type, letters, start, base, look.slant);
		thicken(drawn.cover, drawn.owner, drawn.w, drawn.h, look.embolden * bake_scale);
		out.image = paint(drawn, runs, look);
		out.width = static_cast<f32>(drawn.w) / bake_scale;
		out.height = static_cast<f32>(drawn.h) / bake_scale;
		out.origin_x = start / bake_scale;
		out.baseline = base / bake_scale;
		out.cap_top = (base - type.cap) / bake_scale;
		out.advance = advance / bake_scale;
		return out;
	}

	const baked& cached(const std::string& key, const std::function<baked()>& make)
	{
		static std::mutex mutex;
		static std::map<std::string, std::unique_ptr<baked>> kept;
		std::lock_guard lock(mutex);
		auto& slot = kept[key];
		if (!slot)
			slot = std::make_unique<baked>(make());
		return *slot;
	}

	bool draw_centred(layer& out, const baked& words, f32 centre_x, f32 centre_y, f32 scale, f32 alpha)
	{
		if (!words.image)
			return false;
		const f32 caps_mid = (words.cap_top + words.baseline) / 2.f;
		const f32 x = centre_x - (words.origin_x + words.advance / 2.f) * scale;
		const f32 y = centre_y - caps_mid * scale;
		out.image(layer::b_sprites, words.image.get(), rgb(0xFFFFFF, alpha), x, y, x + words.width * scale, y + words.height * scale);
		return true;
	}
} // namespace rsx::overlays::pbd_ui::lettering
