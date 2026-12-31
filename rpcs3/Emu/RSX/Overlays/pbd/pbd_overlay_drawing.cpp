#include "stdafx.h"
#include "pbd_overlay_drawing.h"
#include "Emu/PBD/platform/display/pbd_controller_glyphs.h"
#include "Emu/RSX/Overlays/overlays.h"
#include "Emu/PBD/core/practice/pbd_practice_menu_model.h"

#include <algorithm>
#include <cmath>

namespace rsx::overlays::pbd_ui
{
	// Writes one line of rich text; without a layer it only measures.
	class rich_line
	{
		layer* m_out;
		const atlas_ref& m_atlas;
		const rich_style& m_style;
		const f32 m_centre, m_base;
		f32 m_x;

		static int plus()
		{
			static const int id = find_sprite("plus");
			return id;
		}
		static int slash()
		{
			static const int id = find_sprite("slash");
			return id;
		}

		void sprite(int id, bool held = false)
		{
			if (id < 0)
				return;
			const auto size = pbd::glyphs::sizes[id];
			const f32 h = id == plus() || id == slash() ? size.h : m_style.glyph_h;
			if (m_out)
				m_out->sprite(m_atlas, id, m_x, m_centre - h / 2.f, h, held ? m_style.held_tint : m_style.glyph_tint);
			m_x += size.w * h / size.h;
		}

		// A button that is shown by its name (a key), as a small plate.
		void key_plate(std::string_view label, bool held)
		{
			const auto wide = utf8_to_u32string(label);
			const f32 width = text_width(m_style.f, wide) + 8.f;
			if (m_out)
			{
				m_out->rect(layer::b_bars, rgb(0x30343b), m_x, m_centre - m_style.glyph_h / 2.f - 2.f, width, m_style.glyph_h + 4.f);
				m_out->text(m_style.f, held ? m_style.held_tint : m_style.glyph_tint, m_x + 4.f, m_base, wide);
			}
			m_x += width;
		}

		void button(std::string_view name, const pbd::controllers::display& device, bool held)
		{
			const auto label = pbd::controllers::glyph_label(name, device);
			if (label.empty())
			{
				const auto direction = name == "up" ? "dpad:u" : name == "down" ? "dpad:d" :
				                                             name == "left"     ? "dpad:l" :
				                                             name == "right"    ? "dpad:r" :
				                                                                  name;
				sprite(glyph_sprite(direction, m_atlas.xbox, m_style.rings), held);
				return;
			}
			if (device.family == "xbox" && (name == "start" || name == "select"))
			{
				sprite(glyph_sprite(name, m_atlas.xbox, m_style.rings), held);
				m_x += 4.f;
			}
			key_plate(label, held);
		}

	public:
		rich_line(layer* out, const atlas_ref& atlas, const rich_style& style, f32 x, f32 centre)
			: m_out(out), m_atlas(atlas), m_style(style), m_centre(centre), m_base(baseline(style.f, centre)), m_x(x) {}

		f32 x() const
		{
			return m_x;
		}
		void words(std::string_view text)
		{
			if (text.empty())
				return;
			const auto wide = utf8_to_u32string(text);
			m_x += m_out ? m_out->text(m_style.f, m_style.color, m_x, m_base, wide) : text_width(m_style.f, wide);
		}
		// The inside of a {glyph} token: every button of the device in use that does it.
		void token(std::string_view text)
		{
			const bool held = text.starts_with("held:");
			if (held)
				text.remove_prefix(5);
			pbd::controllers::with_display(m_atlas.shown, [&](const auto& device)
			{
				bool first = true;
				for (const std::string_view name : pbd::controllers::prompt_tokens(text, device))
				{
					if (!first)
					{
						m_x += 3.f;
						sprite(slash());
						m_x += 3.f;
					}
					first = false;
					button(name, device, held);
				}
			});
		}
		// Between two tokens: '+' for a chord, '/' for a pair.
		void joint(char sign)
		{
			const f32 room = sign == '+' ? 2.f : 3.f;
			m_x += room;
			sprite(sign == '+' ? plus() : slash());
			m_x += room;
		}
	};

	f32 rich_text(layer* out, const atlas_ref& atlas, const rich_style& style, f32 x, f32 centre_y, std::string_view s)
	{
		rich_line line(out, atlas, style, x, centre_y);
		while (!s.empty())
		{
			const usz open = s.find('{');
			const usz close = open == std::string_view::npos ? open : s.find('}', open);
			if (close == std::string_view::npos)
			{
				line.words(s);
				break;
			}
			line.words(s.substr(0, open));
			line.token(s.substr(open + 1, close - open - 1));
			s.remove_prefix(close + 1);
			// A chord or pair continues straight into the next token.
			if (s.size() > 1 && (s[0] == '+' || s[0] == '/') && s[1] == '{')
			{
				line.joint(s[0]);
				s.remove_prefix(1);
			}
		}
		return line.x() - x;
	}

	void band_strip(layer& out, layer::bucket b, color4f tint, f32 left, f32 right, f32 y0, f32 y1)
	{
		auto& ramp = assets::get().ramp;
		constexpr f32 r = band_ramp;
		const f32 mid0 = left + r, mid1 = std::max(mid0, right - r);
		out.image(b, &ramp, tint, left, y0, mid0, y1, 0.f, 0.f, 1.f, 1.f);
		out.image(b, &ramp, tint, mid0, y0, mid1, y1, 1.f, 0.f, 1.f, 1.f);
		out.image(b, &ramp, tint, mid1, y0, mid1 + r, y1, 1.f, 0.f, 0.f, 1.f);
	}

	band_span centred_band(f32 content)
	{
		const f32 left = std::round(640.f - content / 2.f) - band_ramp;
		return {left, left + content + 2.f * band_ramp};
	}

	void band_frame(layer& out, const band_span& at, f32 top, f32 bottom, f32 alpha)
	{
		band_strip(out, layer::b_under, faded(band_fill, alpha), at.left, at.right, top, bottom);
		band_strip(out, layer::b_lines, rgb(0xE9EEED, .16f * alpha), at.left, at.right, top, top + 1.f);
	}

	void toast_frame(layer& out, const band_span& at, f32 drop, f32 alpha)
	{
		const f32 top = 156.f + drop, bottom = top + 34.f;
		band_frame(out, at, top, bottom, alpha);
		band_strip(out, layer::b_lines, rgb(0xE3304F, .75f * alpha), at.left, at.right, bottom - 2.f, bottom);
	}

	void outline(layer& out, color4f c, f32 x, f32 y, f32 w, f32 h)
	{
		out.rect(layer::b_lines, c, x, y, w, 1.f);
		out.rect(layer::b_lines, c, x, y + h - 1.f, w, 1.f);
		out.rect(layer::b_lines, c, x, y + 1.f, 1.f, h - 2.f);
		out.rect(layer::b_lines, c, x + w - 1.f, y + 1.f, 1.f, h - 2.f);
	}

	void gold_selection(layer& out, f32 x, f32 y, f32 w, f32 h)
	{
		auto& store = assets::get();
		out.image(layer::b_focus, &store.gold_wash, white, x, y, x + w, y + h);
		out.image(layer::b_lines, &store.gold_rule, white, x, y + h - 2.f, x + w, y + h);
	}

	void focus_bar(layer& out, f32 x, f32 y, f32 w, f32 h)
	{
		auto& store = assets::get();
		out.image(layer::b_focus, &store.glow, white, x, y - 10.f, x + w, y, 0.f, 0.f, 1.f, 1.f);
		out.image(layer::b_focus, &store.glow, white, x, y + h, x + w, y + h + 10.f, 0.f, 1.f, 1.f, 0.f);
		out.image(layer::b_focus, &store.focus, white, x, y, x + w, y + h);
		out.rect(layer::b_lines, stripe, x, y, 4.f, h);
	}

	f32 tag(layer& out, font* f, color4f fill, color4f ink, f32 x, bool right_aligned, f32 top, std::u32string_view text)
	{
		const f32 w = text_width(f, text) + 18.f;
		const f32 left = right_aligned ? x - w : x;
		out.rect(layer::b_bars, fill, left, top, w, 20.f);
		out.text(f, ink, left + 9.f, baseline(f, top + 10.f), text);
		return w;
	}

	void bar_scrim(layer& out, f32 top)
	{
		out.image(layer::b_under, &assets::get().scrim, white, 0.f, top, overlay::virtual_width, overlay::virtual_height);
	}

	void dialog_frame(layer& out, f32 x, f32 y, f32 w, f32 h)
	{
		out.image(layer::b_under, &assets::get().panel, white, x, y, x + w, y + h);
		out.rect(layer::b_lines, top_edge, x, y, w, 1.f);
		out.rect(layer::b_lines, top_edge, x, y + 1.f, 1.f, h - 3.f);
		out.rect(layer::b_lines, top_edge, x + w - 1.f, y + 1.f, 1.f, h - 3.f);
		out.rect(layer::b_lines, edge_dark, x, y + h - 2.f, w, 2.f);
	}

	void option_bar(layer& out, font* f, f32 x, f32 top, f32 w, std::u32string_view text, bool focus, bool enabled)
	{
		out.rect(layer::b_bars, row_bar, x, top, w, 28.f);
		if (focus)
			focus_bar(out, x, top, w, 28.f);
		out.text(f, label_color(enabled, focus), x + w / 2.f - text_width(f, text) / 2.f, baseline(f, top + 14.f), text);
	}

	void toast_band(layer& out, font* f, std::u32string_view text)
	{
		const auto at = centred_band(text_width(f, text));
		toast_frame(out, at);
		out.text(f, text_1, at.text(), baseline(f, 173.f), text);
	}

	void message_band(layer& out, font* f, std::u32string_view text, f32 alpha)
	{
		const auto at = centred_band(text_width(f, text));
		band_frame(out, at, 92.f, 126.f, alpha);
		out.text(f, faded(text_1, alpha), at.text(), baseline(f, 109.f), text);
	}

	std::u32string fit_text(font* f, std::u32string_view text, f32 max_w)
	{
		if (text_width(f, text) <= max_w)
			return std::u32string(text);
		constexpr char32_t ellipsis = 0x2026;
		const f32 dots = text_width(f, std::u32string_view(&ellipsis, 1));
		f32 x = 0.f, y = 0.f;
		usz n = 0;
		for (; n < text.size(); n++)
		{
			f32 nx = x, ny = y;
			f->get_char(text[n], nx, ny);
			if (nx + dots > max_w)
				break;
			x = nx;
			y = ny;
		}
		return std::u32string(text.substr(0, n)) + ellipsis;
	}

	usz wrap_text(font* f, std::u32string_view text, f32 first_w, f32 rest_w, std::u32string* lines, usz max_lines)
	{
		usz count = 0, start = 0;
		while (start < text.size() && count < max_lines)
		{
			const f32 limit = count ? rest_w : first_w;
			if (count + 1 == max_lines)
			{
				lines[count++] = fit_text(f, text.substr(start), limit);
				break;
			}
			f32 x = 0.f, y = 0.f;
			usz end = start, space = std::u32string_view::npos;
			while (end < text.size())
			{
				f32 nx = x, ny = y;
				f->get_char(text[end], nx, ny);
				if (nx > limit && end > start)
					break;
				if (text[end] == U' ')
					space = end;
				x = nx;
				y = ny;
				end++;
			}
			if (end < text.size() && space != std::u32string_view::npos && space > start)
				end = space;
			lines[count++] = std::u32string(text.substr(start, end - start));
			start = end;
			while (start < text.size() && text[start] == U' ')
				start++;
		}
		return count;
	}

	void panel_frame(layer& out, f32 x0, f32 y0, f32 x1, f32 y1)
	{
		out.image(layer::b_under, &assets::get().panel, white, x0, y0, x1, y1);
		out.rect(layer::b_lines, top_edge, x0, y0, x1 - x0, 1.f);
		out.rect(layer::b_lines, edge_dark, x0, y1 - 2.f, x1 - x0, 2.f);
	}

	void menu_background(layer& out)
	{
		out.shade(layer::b_under, rgb(0x000000, .55f));
		out.fit_across(pbd::overlay_canvas::foot_line);
		bar_scrim(out);
		out.fit_across(pbd::overlay_canvas::menu_line);
	}

	void menu_panel(layer& out, const fonts& type, std::u32string_view title)
	{
		constexpr f32 left = control_bar::left, right = control_bar::right;
		panel_frame(out, left, pbd::practice::menu_panel_top, right, 612.f);
		out.rect(layer::b_lines, hairline, left, 152.f, right - left, 1.f);
		out.text(type.title, text_1, 71.f, baseline(type.title, 132.f), title);
	}

	void menu_column_rule(layer& out)
	{
		out.rect(layer::b_lines, hairline, 384.f, 153.f, 1.f, 457.f);
	}

	void menu_row(layer& out, const fonts& type, f32 top, std::string_view label, bool enabled, bool focus, bool open)
	{
		namespace at = pbd::practice;
		out.rect(layer::b_bars, row_bar, at::menu_list_left, top, at::menu_list_width, at::menu_row_height);
		if (focus)
			focus_bar(out, at::menu_list_left, top, at::menu_list_width, at::menu_row_height);
		out.text(type.label, open ? white : label_color(enabled, focus), at::menu_label_x, baseline(type.label, top + 14.f), utf8_to_u32string(label));
		if (open)
			out.rect(layer::b_lines, gold, at::menu_list_left, top + 25.f, at::menu_stack_left - at::menu_list_left, 3.f);
	}

	void option_stack(layer& out, f32 top, f32 height)
	{
		constexpr f32 left = pbd::practice::menu_stack_left, width = pbd::practice::menu_stack_width;
		out.image(layer::b_under, &assets::get().dropdown, white, left, top, left + width, top + height);
		out.rect(layer::b_lines, top_edge, left, top - 1.f, width, 1.f);
		out.rect(layer::b_lines, edge_dark, left, top + height, width, 2.f);
	}

	void help_line(layer& chrome, const atlas_ref& atlas, const fonts& type, std::string_view help, bool rings)
	{
		if (help.empty())
			return;
		rich_style style{type.body, aqua, 16.f};
		style.rings = rings;
		const f32 width = rich_text(&chrome, atlas, style, control_bar::left, 647.f, help);
		chrome.rect(layer::b_lines, rgb(0x8FC3CA, .38f), control_bar::left, 658.f, width + 4.f, 1.f);
	}

	face_diamond face_diamond_for(const pbd::controllers::display& device)
	{
		const auto positions = pbd::controllers::attack_face_positions(device);
		if (!positions)
			return {};
		// Left, top, bottom, right. PlayStation: Square, Triangle, Cross, Circle; Xbox: X, Y, A, B. Steam Deck and Switch
		// buttons carry no colours of their own.
		if (device.family == "playstation")
			return {true, *positions, {rgb(0xE58BC8), rgb(0x3CC4A2), rgb(0x6E9FEA), rgb(0xF2616A)}};
		if (device.family == "xbox")
			return {true, *positions, {rgb(0x55A8F2), rgb(0xF2C93E), rgb(0x78CB55), rgb(0xF2616A)}};
		return {true, *positions, {text_1, text_1, text_1, text_1}};
	}
} // namespace rsx::overlays::pbd_ui
