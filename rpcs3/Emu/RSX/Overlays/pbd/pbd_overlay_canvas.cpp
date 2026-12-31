#include "stdafx.h"
#include "pbd_overlay_canvas.h"

#include <algorithm>
#include <utility>

namespace rsx::overlays::pbd_ui
{
	fonts preload_fonts()
	{
		fonts out;
		out.title = fontmgr::get(display_font, title_pt);
		out.timer = fontmgr::get(display_font, timer_pt);
		out.label = fontmgr::get(label_font, label_pt);
		out.caption = fontmgr::get(label_font, caption_pt);
		out.body = fontmgr::get(body_font, body_pt);
		for (font* f : {out.title, out.timer, out.label, out.caption, out.body})
			for (const char32_t c : preloaded_pages)
				f->preload(c);
		return out;
	}

	gradient_step gradient_around(std::span<const gradient_stop> stops, f32 t)
	{
		usz k = 0;
		while (k + 2 < stops.size() && t > stops[k + 1].at)
			k++;
		const auto& a = stops[k];
		const auto& b = stops[std::min(k + 1, stops.size() - 1)];
		const f32 span = b.at - a.at;
		return {rgb(a.color, a.alpha), rgb(b.color, b.alpha), span > 0.f ? std::clamp((t - a.at) / span, 0.f, 1.f) : 0.f};
	}

	color4f gradient_at(std::span<const gradient_stop> stops, f32 t)
	{
		const auto step = gradient_around(stops, t);
		const auto mix = [&](f32 from, f32 to)
		{
			return from + (to - from) * step.share;
		};
		return {mix(step.from.r, step.to.r), mix(step.from.g, step.to.g), mix(step.from.b, step.to.b), mix(step.from.a, step.to.a)};
	}

	void raw_rgba::gradient(std::initializer_list<gradient_stop> stops)
	{
		const int n = std::max(w, h);
		for (int i = 0; i < n; i++)
		{
			const color4f c = gradient_at({stops.begin(), stops.size()}, n > 1 ? static_cast<f32>(i) / (n - 1) : 0.f);
			u8* p = pixels.data() + static_cast<usz>(i) * 4;
			p[0] = static_cast<u8>(c.r * 255.f + .5f);
			p[1] = static_cast<u8>(c.g * 255.f + .5f);
			p[2] = static_cast<u8>(c.b * 255.f + .5f);
			p[3] = static_cast<u8>(c.a * 255.f + .5f);
		}
		dirty = true;
	}

	assets::assets()
	{
		panel.gradient({{0.f, 0x0B0304, 1.f}, {.52f, 0x110407, 1.f}, {.86f, 0x22070D, 1.f}, {1.f, 0x2F0810, 1.f}});
		dropdown.gradient({{0.f, 0x170609, 1.f}, {.6f, 0x1E070C, 1.f}, {1.f, 0x2A0910, 1.f}});
		focus.gradient({{0.f, 0xCC2847, 1.f}, {.42f, 0xB42343, 1.f}, {.58f, 0xD23A58, 1.f}, {.66f, 0xC0304F, 1.f}, {.84f, 0x8E1B33, 1.f}, {1.f, 0x5E1224, 1.f}});
		glow.gradient({{0.f, 0xE3304F, 0.f}, {1.f, 0xE3304F, .25f}});
		scrim.gradient({{0.f, 0x0B0304, 0.f}, {64.f / 91.f, 0x0B0304, .66f}, {1.f, 0x0B0304, .74f}});
		ramp.gradient({{0.f, 0xFFFFFF, 0.f}, {1.f, 0xFFFFFF, 1.f}});
		gold_wash.gradient({{0.f, 0xF4B63F, .14f}, {.38f, 0xF4B63F, .05f}, {.72f, 0xF4B63F, 0.f}, {1.f, 0xF4B63F, 0.f}});
		gold_rule.gradient({{0.f, 0xF4B63F, 1.f}, {.3f, 0xF4B63F, .62f}, {1.f, 0xF4B63F, .14f}});
		gold_plate.gradient({{0.f, 0xFFF0B8, 1.f}, {.3f, 0xF2C766, 1.f}, {.62f, 0xC99031, 1.f}, {1.f, 0x8F5F17, 1.f}});
		for (usz i = 0; i < atlases.size(); i++)
		{
			const auto& desc = pbd::glyphs::atlases[i];
			atlases[i] = std::make_unique<image_info>(std::vector<u8>(desc.png, desc.png + desc.png_size));
		}
	}

	assets& assets::get()
	{
		// Process lifetime: overlays and the renderer's per-address image cache may outlive any one overlay.
		static assets* instance = new assets();
		return *instance;
	}

	atlas_ref atlas_ref::pick(f32 output_scale, bool xbox)
	{
		auto& store = assets::get();
		usz chosen = pbd::glyphs::atlases.size() - 1;
		for (usz i = 0; i < pbd::glyphs::atlases.size(); i++)
		{
			if (pbd::glyphs::atlases[i].scale + .01f >= output_scale)
			{
				chosen = i;
				break;
			}
		}
		return {store.atlases[chosen].get(), pbd::glyphs::atlases[chosen].uvs, xbox};
	}

	int find_sprite(std::string_view name)
	{
		for (usz i = 0; i < pbd::glyphs::names.size(); i++)
			if (name == pbd::glyphs::names[i])
				return static_cast<int>(i);
		return -1;
	}

	int glyph_sprite(std::string_view token, bool xbox, bool rings)
	{
		if (token.starts_with("dpad:"))
			return find_sprite("dpad_" + std::string(token.substr(5)));
		if (xbox && rings)
		{
			static constexpr std::array<std::pair<std::string_view, std::string_view>, 4> ringed{
				{{"cross", "xbox_a_ring"}, {"circle", "xbox_b_ring"}, {"square", "xbox_x_ring"}, {"triangle", "xbox_y_ring"}}};
			for (const auto& [from, to] : ringed)
				if (token == from)
					return find_sprite(to);
		}
		if (xbox)
		{
			static constexpr std::array<std::pair<std::string_view, std::string_view>, 12> swap{{{"cross", "xbox_a"}, {"circle", "xbox_b"}, {"square", "xbox_x"}, {"triangle", "xbox_y"},
				{"l1", "xbox_lb"}, {"r1", "xbox_rb"}, {"l2", "xbox_lt"}, {"r2", "xbox_rt"},
				{"l3", "xbox_ls"}, {"r3", "xbox_rs"}, {"select", "xbox_view"}, {"start", "xbox_menu"}}};
			for (const auto& [from, to] : swap)
				if (token == from)
					return find_sprite(to);
		}
		return find_sprite(token);
	}

	void layer::fit_across(f32 line)
	{
		m_fit = pbd::overlay_canvas::across(pbd::display_shape::requested(), line);
	}

	void layer::natural()
	{
		m_fit = {};
	}

	void layer::place(compiled_resource::command& cmd, usz first) const
	{
		if (m_fit == pbd::overlay_canvas::fit{})
			return;
		for (usz i = first; i < cmd.verts.size(); ++i)
		{
			cmd.verts[i].x() = m_fit.x(cmd.verts[i].x());
			cmd.verts[i].y() = m_fit.y(cmd.verts[i].y());
		}
	}

	void layer::shade(bucket b, color4f c)
	{
		const auto fit = std::exchange(m_fit, {});
		rect(b, c, 0.f, 0.f, pbd::overlay_canvas::width, pbd::overlay_canvas::height);
		m_fit = fit;
	}

	void layer::rect(bucket b, color4f c, f32 x, f32 y, f32 w, f32 h)
	{
		if (w <= 0.f || h <= 0.f || c.a <= 0.f)
			return;
		auto& cmd = find(b, image_resource_id::none, nullptr, nullptr, c);
		const usz first = cmd.verts.size();
		push(cmd, x, y, x + w, y + h, 0.f, 0.f, 1.f, 1.f);
		place(cmd, first);
	}

	void layer::image(bucket b, const image_info_base* img, color4f tint, f32 x0, f32 y0, f32 x1, f32 y1,
		f32 u0, f32 v0, f32 u1, f32 v1, f32 slant)
	{
		if (!img || x1 <= x0 || y1 <= y0 || tint.a <= 0.f)
			return;
		auto& cmd = find(b, image_resource_id::raw_image, img, nullptr, tint);
		const usz first = cmd.verts.size();
		push(cmd, x0, y0, x1, y1, u0, v0, u1, v1);
		for (usz i = first; i < cmd.verts.size(); ++i)
			cmd.verts[i].x() += (y1 - cmd.verts[i].y()) * slant;
		place(cmd, first);
	}

	void layer::polygon(bucket b, const image_info_base* img, color4f tint, std::span<const shape_point> corners, f32 x0, f32 y0, f32 x1, f32 y1,
		f32 u0, f32 v0, f32 u1, f32 v1)
	{
		if (corners.size() < 3 || x1 <= x0 || y1 <= y0 || tint.a <= 0.f)
			return;
		auto& cmd = img ? find(b, image_resource_id::raw_image, img, nullptr, tint) : find(b, image_resource_id::none, nullptr, nullptr, tint);
		const usz first = cmd.verts.size();
		const auto corner = [&](const shape_point& p)
		{
			cmd.verts.emplace_back(p.x, p.y, u0 + (p.x - x0) / (x1 - x0) * (u1 - u0), v0 + (p.y - y0) / (y1 - y0) * (v1 - v0));
		};
		for (usz i = 1; i + 1 < corners.size(); ++i)
		{
			corner(corners[0]);
			corner(corners[i]);
			corner(corners[i + 1]);
			corner(corners[i + 1]);
		}
		place(cmd, first);
	}

	void layer::polygon(bucket b, color4f c, std::span<const shape_point> corners)
	{
		polygon(b, nullptr, c, corners, 0.f, 0.f, 1.f, 1.f);
	}

	f32 layer::sprite(const atlas_ref& atlas, int id, f32 x, f32 y, f32 h, color4f tint)
	{
		if (id < 0 || id >= pbd::glyphs::sprite_count || !atlas.image)
			return 0.f;
		const auto size = pbd::glyphs::sizes[id];
		const f32 height = h > 0.f ? h : size.h;
		const f32 width = size.w * height / size.h;
		const auto& uv = atlas.uvs[id];
		image(b_sprites, atlas.image, tint, x, y, x + width, y + height, uv.u0, uv.v0, uv.u1, uv.v1);
		return width;
	}

	f32 layer::text(font* f, color4f c, f32 x, f32 base, std::u32string_view s, f32 scale, f32 slant)
	{
		if (!f || s.empty())
			return 0.f;
		const f32 full = text_width(f, s) * scale;
		draw_text(f, c, x, base, s, scale, slant);
		return full;
	}

	void layer::draw_text(font* f, color4f c, f32 x, f32 base, std::u32string_view s, f32 scale, f32 slant)
	{
		if (!f || s.empty())
			return;
		// render_text drops spaces at the start of a line, so a segment such as " restarts here" after a glyph
		// would sit flush against it. Advance past the leading spaces here and render the rest.
		usz lead = 0;
		while (lead < s.size() && s[lead] == U' ')
			lead++;
		if (lead == s.size())
			return;
		x += text_width(f, s.substr(0, lead)) * scale;
		const std::u32string copy(s.substr(lead));
		auto verts = f->render_text(copy.c_str());
		if (c.a > 0.f && !verts.empty())
		{
			auto& cmd = find(b_text, image_resource_id::font_file, nullptr, f, c);
			for (auto& v : verts)
			{
				v.x() = x + (v.x() - v.y() * slant) * scale;
				v.y() = base + v.y() * scale;
			}
			const usz first = cmd.verts.size();
			cmd.verts.insert(cmd.verts.end(), verts.begin(), verts.end());
			place(cmd, first);
		}
	}

	void layer::text_quads(font* f, color4f c, f32 x, f32 base, std::span<const vertex> verts, f32 scale, f32 slant, f32 y0, f32 y1)
	{
		if (verts.empty() || c.a <= 0.f)
			return;
		auto& cmd = find(b_text, image_resource_id::font_file, nullptr, f, c);
		const usz first = cmd.verts.size();
		for (usz q = 0; q + 3 < verts.size(); q += 4)
		{
			std::array<vertex, 4> quad{verts[q], verts[q + 1], verts[q + 2], verts[q + 3]};
			for (auto& v : quad)
			{
				v.x() = x + (v.x() - v.y() * slant) * scale;
				v.y() = base + v.y() * scale;
			}
			if (y0 == y1)
			{
				cmd.verts.insert(cmd.verts.end(), quad.begin(), quad.end());
				continue;
			}
			const f32 top = quad[0].y(), bottom = quad[2].y();
			const f32 cut_top = std::max(top, y0), cut_bottom = std::min(bottom, y1);
			if (bottom <= top || cut_bottom <= cut_top)
				continue;
			const auto at = [&](vertex upper, vertex lower, f32 y)
			{
				const f32 t = (y - top) / (bottom - top);
				vertex v = upper;
				v.x() = upper.x() + (lower.x() - upper.x()) * t;
				v.y() = y;
				v.w() = upper.w() + (lower.w() - upper.w()) * t;
				return v;
			};
			cmd.verts.push_back(at(quad[0], quad[2], cut_top));
			cmd.verts.push_back(at(quad[1], quad[3], cut_top));
			cmd.verts.push_back(at(quad[0], quad[2], cut_bottom));
			cmd.verts.push_back(at(quad[1], quad[3], cut_bottom));
		}
		place(cmd, first);
	}

	void layer::flush(compiled_resource& out)
	{
		const f32 left = pbd::overlay_canvas::shown(pbd::display_shape::requested()).left;
		for (auto& list : m_buckets)
			for (auto& cmd : list)
			{
				if (cmd.verts.empty())
					continue;
				if (left == 0.f)
				{
					out.append(cmd);
					continue;
				}
				auto moved = cmd;
				for (auto& v : moved.verts)
					v.x() -= left;
				out.append(moved);
			}
	}

	compiled_resource::command& layer::find(bucket b, u8 texture, const void* external, font* f, color4f c)
	{
		for (auto& cmd : m_buckets[b])
		{
			if (cmd.config.texture_ref == texture && cmd.config.external_data_ref == external && cmd.config.font_ref == f && cmd.config.color == c)
				return cmd;
		}
		compiled_resource::command cmd;
		if (f)
			cmd.config.set_font(f);
		else
			cmd.config.set_image_resource(texture);
		cmd.config.external_data_ref = external;
		cmd.config.color = c;
		m_buckets[b].push_back(std::move(cmd));
		return m_buckets[b].back();
	}

	void layer::push(compiled_resource::command& cmd, f32 x0, f32 y0, f32 x1, f32 y1, f32 u0, f32 v0, f32 u1, f32 v1)
	{
		cmd.verts.emplace_back(x0, y0, u0, v0);
		cmd.verts.emplace_back(x1, y0, u1, v0);
		cmd.verts.emplace_back(x0, y1, u0, v1);
		cmd.verts.emplace_back(x1, y1, u1, v1);
	}
} // namespace rsx::overlays::pbd_ui
