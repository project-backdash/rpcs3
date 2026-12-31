#include "stdafx.h"
#include "pbd_notice_drawing.h"
#include "pbd_overlay_drawing.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rsx::overlays::pbd_ui::notices
{
	bool bundled(std::string_view file)
	{
		static std::mutex mutex;
		static std::vector<std::pair<std::string, bool>> known;
		std::lock_guard lock(mutex);
		for (const auto& [name, ok] : known)
			if (name == file)
				return ok;
		const bool ok = fs::is_file(fs::get_executable_dir() + "/fonts/" + std::string(file));
		if (!ok)
			rsx_log.error("PBD notices: the bundled face %s is missing; its words are left out.", file);
		known.emplace_back(std::string(file), ok);
		return ok;
	}

	const faces& type()
	{
		static const faces value = []
		{
			faces out;
			out.display = bundled(display_font);
			if (out.display)
			{
				out.chrome = fontmgr::get(display_font, 36);
				out.name = fontmgr::get(display_font, 25);
				out.row = fontmgr::get(display_font, 13);
				out.row_end = fontmgr::get(display_font, 16);
			}
			if (bundled(label_font))
			{
				out.caption = fontmgr::get(label_font, 11);
				out.line = fontmgr::get(label_font, 14);
			}
			if (bundled(body_font))
				out.prompt = fontmgr::get(body_font, 13);
			for (font* f : {out.chrome, out.name, out.row, out.row_end, out.caption, out.line, out.prompt})
			{
				if (!f)
					continue;
				f->preload(U'A');
				f->preload(char32_t{0x2013});
			}
			return out;
		}();
		return value;
	}

	static f32 place_x(f32 x, f32 width, align a)
	{
		return a == align::left ? x : a == align::centre ? std::round(x - width / 2.f) :
		                                                   x - width;
	}

	f32 tracked(layer* out, font* f, color4f ink, f32 x, f32 centre, std::u32string_view text, f32 scale, f32 tracking, align a, f32 slant)
	{
		if (!f || text.empty())
			return 0.f;
		const f32 space = tracking * em_of(f) * scale;
		f32 width = 0.f;
		for (const char32_t c : text)
			width += text_width(f, std::u32string_view(&c, 1)) * scale + space;
		width -= space;
		if (!out)
			return width;
		f32 pen = place_x(x, width, a);
		const f32 base = baseline(f, centre, scale);
		for (const char32_t c : text)
			pen += out->text(f, ink, pen, base, std::u32string_view(&c, 1), scale, slant) + space;
		return width;
	}

	// The letters are drawn twice, a third of a unit apart, which gives the bundled Barlow 600 the weight of the captions'
	// Barlow 700.
	f32 caption(layer& out, f32 x, f32 centre, std::string_view words, align a, color4f ink)
	{
		const auto& f = type();
		const auto text = utf8_to_u32string(pbd::set_notices::upper(words));
		const f32 scale = scale_for(f.caption, 12.f);
		const f32 width = tracked(nullptr, f.caption, ink, x, centre, text, scale, .2f);
		const f32 left = place_x(x, width, a);
		tracked(&out, f.caption, rgb(0x000000, .75f * ink.a), left + 1.f, centre + 1.f, text, scale, .2f);
		tracked(&out, f.caption, ink, left, centre, text, scale, .2f);
		tracked(&out, f.caption, ink, left + .33f, centre, text, scale, .2f);
		return width;
	}

	f32 line(layer& out, f32 x, f32 centre, std::string_view words, align a, color4f ink, f32 slant)
	{
		const auto& f = type();
		if (!f.line || words.empty())
			return 0.f;
		const auto text = utf8_to_u32string(words);
		const f32 width = text_width(f.line, text);
		const f32 left = place_x(x, width, a), base = baseline(f.line, centre);
		out.text(f.line, rgb(0x000000, .8f * ink.a), left + 1.f, base + 1.5f, text, 1.f, slant);
		out.text(f.line, ink, left, base, text, 1.f, slant);
		return width;
	}

	f32 chrome(layer* out, f32 x, f32 centre, std::string_view words, f32 em, bool gold, align a, bool upright)
	{
		const auto& f = type();
		if (!f.chrome || words.empty())
			return 0.f;
		const auto text = utf8_to_u32string(words);
		const f32 scale = scale_for(f.chrome, em), slant = upright ? 0.f : .2f;
		const f32 width = text_width(f.chrome, text) * scale;
		if (!out)
			return width;
		const f32 left = place_x(x, width, a), base = baseline(f.chrome, centre, scale);
		// Keep the same glyph positions for the shadow, rim and all eight colour bands.
		const auto lead = text.find_first_not_of(U' ');
		if (lead == std::u32string::npos)
			return width;
		const f32 indent = text_width(f.chrome, std::u32string_view(text).substr(0, lead)) * scale;
		const auto verts = f.chrome->render_text(text.c_str() + lead);
		out->text_quads(f.chrome, rgb(0x000000, .85f), left + indent, base + 2.f, verts, scale, slant);
		for (const auto& [dx, dy] : {std::pair{-1.f, 0.f}, std::pair{1.f, 0.f}, std::pair{0.f, -1.f}, std::pair{0.f, 1.f}})
			out->text_quads(f.chrome, rgb(0x000000, .9f), left + dx + indent, base + dy, verts, scale, slant);
		// The gradient runs over the line box (1.1 em); eight bands over the letters.
		static constexpr std::array<gradient_stop, 4> steel{{{0.f, 0xFFFFFF}, {.44f, 0xFFFFFF}, {.56f, 0xD9DDE3}, {1.f, 0x9AA3AD}}};
		static constexpr std::array<gradient_stop, 5> warm{{{0.f, 0xFFF7D6}, {.36f, 0xFFE28E}, {.54f, 0xF2B844}, {.76f, 0xC98A22}, {1.f, 0x8F5F17}}};
		const auto stops = gold ? std::span<const gradient_stop>(warm) : std::span<const gradient_stop>(steel);
		const f32 box_top = centre - .55f * em, box_h = 1.1f * em;
		constexpr int bands = 8;
		const f32 top = centre - .5f * em, bottom = centre + .5f * em;
		for (int i = 0; i < bands; ++i)
		{
			const f32 y0 = top + (bottom - top) * static_cast<f32>(i) / bands, y1 = top + (bottom - top) * static_cast<f32>(i + 1) / bands;
			const f32 mid = (y0 + y1) / 2.f;
			out->text_quads(f.chrome, gradient_at(stops, (mid - box_top) / box_h), left + indent, base, verts, scale, slant, i ? y0 : -1e9f, i + 1 < bands ? y1 : 1e9f);
		}
		return width;
	}

	void score(layer& out, f32 centre_x, f32 centre_y, u32 left, u32 right, f32 em)
	{
		const auto lhs = std::to_string(left), rhs = std::to_string(right);
		const f32 gap = .22f * em, dash_w = .5f * em, dash_h = .12f * em;
		const f32 left_w = chrome(nullptr, 0.f, 0.f, lhs, em, false, align::left, true), right_w = chrome(nullptr, 0.f, 0.f, rhs, em, false, align::left, true);
		if (left_w <= 0.f)
			return;
		const f32 x = std::round(centre_x - (left_w + gap + dash_w + gap + right_w) / 2.f);
		chrome(&out, x, centre_y, lhs, em, false, align::left, true);
		chrome(&out, x + left_w + 2.f * gap + dash_w, centre_y, rhs, em, false, align::left, true);
		const f32 dash_x = x + left_w + gap, dash_y = centre_y - dash_h / 2.f;
		const auto& ramp = assets::get().ramp;
		out.image(layer::b_sprites, &ramp, rgb(0x000000, .9f), dash_x - 1.f, dash_y - 1.f, dash_x + dash_w + 1.f, dash_y + dash_h + 1.f, 1.f, 0.f, 1.f, 1.f, .36f);
		out.image(layer::b_sprites, &ramp, rgb(0xECEEF1), dash_x, dash_y, dash_x + dash_w, dash_y + dash_h, 1.f, 0.f, 1.f, 1.f, .36f);
	}

	// A name over the game picture: display caps in white with a dark rim and shadow, no fill behind it.
	static f32 outlined_name(layer& out, f32 x, f32 centre, std::string_view words, f32 em, align a)
	{
		const auto& f = type();
		if (!f.name || words.empty())
			return 0.f;
		const auto text = utf8_to_u32string(pbd::set_notices::upper(words));
		const f32 scale = scale_for(f.name, em), spacing = .1f;
		const f32 width = tracked(nullptr, f.name, white, x, centre, text, scale, spacing);
		const f32 left = place_x(x, width, a);
		tracked(&out, f.name, rgb(0x000000, .8f), left, centre + 3.f, text, scale, spacing);
		for (const auto& [dx, dy] : {std::pair{-2.f, 0.f}, std::pair{2.f, 0.f}, std::pair{0.f, -2.f}, std::pair{0.f, 2.f}, std::pair{1.5f, 1.5f},
				 std::pair{-1.5f, -1.5f}, std::pair{1.5f, -1.5f}, std::pair{-1.5f, 1.5f}})
			tracked(&out, f.name, rgb(0x000000), left + dx, centre + dy, text, scale, spacing);
		tracked(&out, f.name, white, left, centre, text, scale, spacing);
		return width;
	}

	const image_info* picture(u32 id)
	{
		static std::mutex mutex;
		static std::array<std::unique_ptr<image_info>, art::picture_count> decoded{};
		static std::array<bool, art::picture_count> tried{};
		if (id >= art::picture_count)
			return nullptr;
		std::lock_guard lock(mutex);
		if (!tried[id])
		{
			if (const auto bytes = art::get(id))
			{
				tried[id] = true;
				decoded[id] = std::make_unique<image_info>(*bytes);
			}
		}
		return drawable(decoded[id]);
	}
	const image_info* picture(art::picture id)
	{
		return picture(static_cast<u32>(id));
	}
	static const image_info* rank_badge(u32 rank)
	{
		static std::mutex mutex;
		static std::array<std::unique_ptr<image_info>, pbd::game_profile::top_rank + 1> decoded{};
		if (rank > pbd::game_profile::top_rank)
			return nullptr;
		std::lock_guard lock(mutex);
		auto& slot = decoded[rank];
		if (!slot)
			if (const auto bytes = art::rank_badge(rank))
				slot = std::make_unique<image_info>(*bytes);
		return drawable(slot);
	}

	// The placement plate's lettering: "Placing" in white and the count in gold, leaning 12 degrees with a thick black outline
	// and a soft shadow, as the game letters its rank plates. The game's lettering is a heavy, wide italic: Barlow 600
	// thickened by 1 and widened 12 % comes close to it, as the launcher letters the same plate. Baked once per count at Set
	// complete's size.
	const lettering::baked& placing_letters(u32 done, u32 total)
	{
		return lettering::cached("placing-" + std::to_string(done) + "/" + std::to_string(total), [&]
			{
				lettering::style look;
				look.em = 30.2f;
				look.slant = .21f;
				look.tracking = .015f;
				look.widen = 1.12f;
				look.embolden = 1.f;
				look.outline = 3.2f;
				look.shadow_dx = 1.8f;
				look.shadow_dy = 2.3f;
				look.shadow_blur = .9f;
				look.shadow_alpha = .7f;
				return lettering::bake(lettering::bundled_face(label_font),
					{{U"Placing ", 0xFFFFFF}, {utf8_to_u32string(std::to_string(done) + "/" + std::to_string(total)), 0xFFD24A, 1.f, 3.7f}}, look);
			});
	}

	void draw_plate(layer& out, const plate& shown, f32 x, f32 y, f32 w, f32 h, f32 alpha)
	{
		if (shown.shown == plate::kind::rank)
		{
			if (const auto* badge = rank_badge(shown.rank))
			{
				const f32 fit = std::min(w / static_cast<f32>(badge->w), h / static_cast<f32>(badge->h));
				const f32 bw = badge->w * fit, bh = badge->h * fit;
				const f32 bx = x + (w - bw) / 2.f, by = y + (h - bh) / 2.f;
				out.image(layer::b_bars, badge, rgb(0xFFFFFF, alpha), bx, by, bx + bw, by + bh);
				return;
			}
			if (const auto name = pbd::game_overlay::rank_name(pbd::game_profile::rank_byte(shown.rank)); !name.empty())
				line(out, x + w / 2.f, y + h / 2.f, name, align::centre, rgb(0xFFFFFF, alpha));
			return;
		}
		if (shown.shown != plate::kind::placing)
			return;
		if (const auto* stone = picture(art::picture::placement_stone))
			out.image(layer::b_bars, stone, rgb(0xFFFFFF, alpha), x, y, x + w, y + h);
		// The lettering is baked at Set complete's size and fits 436 of the stone's 492 width; its capitals sit a touch below
		// the stone's middle, as on the stock plates.
		const auto& words = placing_letters(shown.done, shown.total);
		const f32 scale = std::min(h / at::big_placing_h, w * 436.f / 492.f / std::max(1.f, words.advance));
		if (!lettering::draw_centred(out, words, x + w * .5f, y + h * .525f, scale, alpha))
			line(out, x + w / 2.f, y + h / 2.f, pbd::set_notices::placing_words(shown.done, shown.total), align::centre, rgb(0xFFFFFF, alpha));
	}

	// "Placement Match" on the gold pill in the plates' lettering (Barlow 600 thickened and widened 14 %), leaning 12 degrees,
	// crisp, with a faint warm halo and a brown shade, within the pill's lettering width (724 of its 1000).
	const lettering::baked& pill_letters()
	{
		return lettering::cached("pill", []
			{
				lettering::style look;
				look.em = 52.5f;
				look.slant = .21f;
				look.tracking = .033f;
				look.widen = 1.14f;
				look.embolden = 2.3f;
				look.glow_blur = 2.7f;
				look.glow_rgb = 0xFFF6D6;
				look.glow_alpha = .1f;
				look.shadow_dx = 2.f;
				look.shadow_dy = 2.7f;
				look.shadow_alpha = .55f;
				look.shadow_rgb = 0x5A3400;
				return lettering::bake(lettering::bundled_face(label_font), {{U"Placement Match", 0xFFFFFF}}, look);
			});
	}

	void draw_pill(layer& out, f32 x, f32 y, f32 w, f32 h)
	{
		const f32 unit = w / 1000.f;
		if (const auto* pill = picture(art::picture::placement_match))
		{
			out.image(layer::b_bars, pill, white, x, y, x + w, y + h);
			// Baked at the intro's size; fitted to the pill's lettering width, 4 right of the pill's middle and 2 above it.
			const auto& words = pill_letters();
			const f32 fit = 724.f * unit / std::max(1.f, words.advance);
			lettering::draw_centred(out, words, x + 504.f * unit, y + 198.f * unit, std::min(w / at::pill_w, fit));
			return;
		}
		const auto& f = type();
		const auto words = utf8_to_u32string("PLACEMENT MATCH");
		const f32 scale = scale_for(f.line, std::max(12.f, 60.f * unit));
		tracked(&out, f.line, gold, x + w / 2.f, y + h / 2.f, words, scale, .12f, align::centre);
	}

	// The game's stake words where we place them, in its condensed bold italic (Barlow 600 narrowed and thickened): white, a
	// little see-through, tracked, leaning, in the game's green glow for a promotion chance and its dark red for a demotion
	// risk.
	static const lettering::baked& stake_letters(model::stake_word word)
	{
		const bool promotion = word == model::stake_word::promotion;
		return lettering::cached(promotion ? "stake-promotion" : "stake-demotion", [&]
			{
				lettering::style look;
				look.em = 21.f;
				look.slant = .21f;
				look.tracking = .08f;
				look.widen = .86f;
				look.embolden = .5f;
				look.glow_spread = .6f;
				look.glow_blur = 1.f;
				look.glow_rgb = promotion ? 0x36BE46 : 0x3A0E14;
				look.glow_alpha = 1.f;
				return lettering::bake(lettering::bundled_face(label_font), {{utf8_to_u32string(model::stake_words(word)), 0xF6F7F3, .92f}}, look);
			});
	}
	void draw_stake(layer& out, model::stake_word word, f32 edge, f32 top, bool right_aligned)
	{
		if (word == model::stake_word::none)
			return;
		const auto& words = stake_letters(word);
		if (!words.image)
			return;
		const f32 centre_y = top + at::stake_h / 2.f;
		const f32 centre_x = right_aligned ? edge - words.advance / 2.f : edge + words.advance / 2.f;
		lettering::draw_centred(out, words, centre_x, centre_y);
	}

	shades::shades()
	{
		left.gradient({{0.f, 0x060203, .9f}, {.3f, 0x060203, .72f}, {.58f, 0x060203, .25f}, {.8f, 0x060203, 0.f}, {1.f, 0x060203, 0.f}});
		left_deep.gradient({{0.f, 0x060203, .94f}, {.34f, 0x060203, .86f}, {.5f, 0x060203, .5f}, {.7f, 0x060203, 0.f}, {1.f, 0x060203, 0.f}});
		top.gradient({{0.f, 0x060203, .78f}, {.55f, 0x060203, .5f}, {1.f, 0x060203, 0.f}});
		bottom.gradient({{0.f, 0x060203, 0.f}, {1.f, 0x060203, .72f}});
		row.gradient({{0.f, 0x08080A, .95f}, {.8f, 0x08080A, .95f}, {1.f, 0x08080A, 0.f}});
		row_mid.gradient({{0.f, 0x08080A, 0.f}, {.18f, 0x08080A, .95f}, {.82f, 0x08080A, .95f}, {1.f, 0x08080A, 0.f}});
		band.gradient({{0.f, 0x0A0A0C, .8f}, {.7f, 0x0A0A0C, .62f}, {1.f, 0x0A0A0C, 0.f}});
	}
	const shades& shades::get()
	{
		// Process lifetime: the renderer caches images by address.
		static const shades* instance = new shades();
		return *instance;
	}

	void held_frame(layer& out, f32 shade, int menu_side, bool deep)
	{
		const auto& s = shades::get();
		const auto& p = at::picture();
		out.shade(layer::b_under, rgb(0x050203, shade));
		out.image(layer::b_under, &s.top, white, p.left, 0.f, p.right, 220.f);
		out.image(layer::b_under, &s.bottom, white, p.left, 610.f, p.right, 720.f);
		const auto& side = deep ? s.left_deep : s.left;
		if (menu_side == 0)
			out.image(layer::b_under, &side, white, p.left, 0.f, p.right, 720.f);
		else if (menu_side == 1)
			out.image(layer::b_under, &side, white, p.left, 0.f, p.right, 720.f, 1.f, 0.f, 0.f, 1.f);
	}

	void plate_row(layer& out, const atlas_ref& atlas, const row_view& row, f32 x, f32 top, f32 w, align side, u32 player, bool last)
	{
		const auto& s = shades::get();
		const auto& f = type();
		const f32 h = at::row_h;
		if (side == align::centre)
			out.image(layer::b_bars, &s.row_mid, white, x, top, x + w, top + h);
		else
		{
			const bool right = side == align::right;
			out.image(layer::b_bars, &s.row, white, x, top, x + w, top + h, right ? 1.f : 0.f, 0.f, right ? 0.f : 1.f, 1.f);
		}
		out.rect(layer::b_lines, rgb(0xFFFFFF, .16f), x, top, w, 1.f);
		if (last)
			out.rect(layer::b_lines, rgb(0xFFFFFF, .10f), x, top + h, w, 1.f);
		const bool gold_row = row.chosen || (row.focus && row.enabled);
		if (gold_row)
		{
			const f32 start = x + (side == align::right ? -5.f : 5.f);
			out.image(layer::b_focus, &assets::get().gold_plate, white, start, top + 3.f, start + w, top + h - 3.f, 0.f, 0.f, 1.f, 1.f, .25f);
			out.rect(layer::b_lines, rgb(0xFFF5D5, .7f), start + 6.f, top + 3.f, w - 8.f, 1.f);
			out.rect(layer::b_lines, rgb(0x3A2405, .85f), start, top + h - 4.f, w - 2.f, 1.f);
		}
		if (row.focus && row.enabled)
			out.sprite(atlas, find_sprite(side == align::right ? "arrow_l" : "arrow_r"), side == align::right ? x + w + 4.f : x - 16.f,
				top + (h - 12.f) / 2.f, 12.f, side_color[player & 1]);
		const color4f ink = gold_row ? chosen_ink : row.enabled ? row_ink :
		                                                          rgb(0xE9EEED, .38f);
		const auto label = utf8_to_u32string(pbd::set_notices::upper(row.label));
		const f32 centre = top + at::row_label_y;
		const f32 slant = gold_row ? .2f : 0.f;
		const f32 natural_w = tracked(nullptr, f.row, ink, 0.f, centre, label, 1.f, .09f);
		const f32 scale = natural_w > 0.f ? std::min(1.f, (w - 40.f) / natural_w) : 1.f;
		const f32 label_w = natural_w * scale;
		const f32 label_x = side == align::right ? x + w - 20.f - label_w : side == align::centre ? std::round(x + (w - label_w) / 2.f) :
		                                                                                            x + 20.f;
		tracked(&out, f.row, ink, label_x, centre, label, scale, .09f, align::left, slant);
		if (row.end.empty())
			return;
		const f32 end_x = side == align::right ? x + w - 20.f : side == align::centre ? x + w / 2.f :
		                                                                                x + 20.f;
		const auto detail = row.end_is_count ? "Auto-select in " + row.end + "s" : row.end;
		caption(out, end_x, top + at::row_detail_y, detail, side, gold_row ? rgb(0x1B1106, .9f) : caption_ink);
	}

	f32 choice_rows(layer& out, const atlas_ref& atlas, const pbd::game_overlay::snapshot& panel, f32 x, f32 top, f32 w, align side, u32 player)
	{
		const auto counted = model::countdown_row(panel);
		const u32 count = std::min<u32>(panel.row_count, pbd::game_overlay::max_rows);
		for (u32 i = 0; i < count; ++i)
		{
			const auto& row = panel.rows[i];
			row_view view;
			view.label = row.label;
			view.enabled = row.enabled;
			view.chosen = panel.chosen == i;
			view.focus = i == panel.selected && row.enabled && !view.chosen;
			view.end_is_count = counted == i && !(view.chosen && !row.detail.empty());
			view.end = view.end_is_count ? std::to_string(pbd::game_overlay::countdown_at(panel.timer, pbd::unix_ms()).seconds) : row.detail;
			plate_row(out, atlas, view, x, top + at::row_h * static_cast<f32>(i), w, side, player, i + 1 == count);
		}
		return top + at::row_h * static_cast<f32>(count);
	}

	void prompts(layer& out, const atlas_ref& atlas, const std::vector<control_bar::prompt>& items, bool right)
	{
		const auto& f = type();
		font* face = f.prompt;
		if (!face || items.empty())
			return;
		const auto& p = at::picture();
		if (right)
			prompts_right(out, atlas, face, p.margin_right(), at::prompt_y, items);
		else
			prompt_bar(out, atlas, face, p.margin_left(), at::prompt_y, p.margin_right(), items);
	}

	void status_dot_at(layer& out, u32 player, std::string_view words, f32 x, f32 centre, align a)
	{
		const auto& f = type();
		if (!f.prompt || words.empty())
			return;
		const auto text = utf8_to_u32string(words);
		const f32 width = 14.f + text_width(f.prompt, text);
		const f32 left = place_x(x, width, a) + 14.f;
		out.rect(layer::b_lines, rgb(0x000000, .6f), left - 15.f, centre - 5.f, 10.f, 10.f);
		out.rect(layer::b_lines, side_color[player & 1], left - 14.f, centre - 4.f, 8.f, 8.f);
		out.text(f.prompt, rgb(0x000000, .8f), left + 1.f, baseline(f.prompt, centre) + 1.5f, text);
		out.text(f.prompt, text_1, left, baseline(f.prompt, centre), text);
	}

	f32 net_line(layer* out, u32 bars, std::string_view words, f32 x, f32 centre, align a, font* fallback)
	{
		const auto& f = type();
		font* line = f.line ? f.line : fallback;
		const auto text = utf8_to_u32string(words);
		constexpr f32 bars_w = 4 * 3.f + 3 * 2.f;
		const f32 width = bars_w + 7.f + (line ? text_width(line, text) * .82f : 0.f);
		if (!out)
			return width;
		const f32 left = place_x(x, width, a);
		const auto signal = model::signal_of(bars);
		const color4f lit = signal == model::signal::good ? rgb(0x3DDC84) : signal == model::signal::fair ? rgb(0xFFA629) :
		                                                                                                    rgb(0xFF4D4D);
		for (u32 i = 0; i < 4; ++i)
		{
			const f32 bh = 4.f + 3.f * i;
			out->rect(layer::b_bars, rgb(0x000000, .6f), left + i * 5.f - .5f, centre + 6.5f - bh - .5f, 4.f, bh + 1.f);
			out->rect(layer::b_bars, i < bars ? lit : rgb(0xFFFFFF, .25f), left + i * 5.f, centre + 6.5f - bh, 3.f, bh);
		}
		if (line)
		{
			const f32 tx = left + bars_w + 7.f, base = baseline(line, centre, .82f);
			out->text(line, rgb(0x000000, .8f), tx + 1.f, base + 1.5f, text, .82f);
			out->text(line, text_1, tx, base, text, .82f);
		}
		return width;
	}

	void card(layer& out, const card_view& view, f32 x, align a, f32 caption_y, f32 name_y, f32 plate_top)
	{
		caption(out, a == align::left ? x + 2.f : a == align::right ? x - 2.f :
																	  x,
			caption_y, view.character, a);
		outlined_name(out, x, name_y, view.name, at::card_name_em, a);
		const bool placing = view.shown.shown == plate::kind::placing;
		const f32 w = placing ? at::placing_w : at::rank_w;
		const f32 px = a == align::left ? x - at::card_plate_inset : a == align::right ? x + at::card_plate_inset - w :
		                                                                                 std::round(x - w / 2.f);
		draw_plate(out, view.shown, px, plate_top, w, at::rank_h);
	}
} // namespace rsx::overlays::pbd_ui::notices
