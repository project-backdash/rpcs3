#include "stdafx.h"
#include "pbd_costume_drawing.h"
#include "pbd_overlay_drawing.h"
#include "pbd_versus_drawing.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/core/customs/pbd_picture_facing.h"

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace rsx::overlays::pbd_ui::costume
{
	struct art
	{
		std::array<raw_rgba, 2> panels{raw_rgba{1, 256}, raw_rgba{1, 256}};
		raw_rgba orange{1, 32};
		art()
		{
			panels[0].gradient({{0.f, 0xA53842, .98f}, {.04f, 0xAF161E, .98f}, {.22f, 0x961018, .98f}, {.55f, 0x50090C, .98f}, {.92f, 0x000000, .98f}});
			panels[1].gradient({{0.f, 0x3182B5, .98f}, {.04f, 0x1571AF, .98f}, {.22f, 0x116096, .98f}, {.55f, 0x093250, .98f}, {.92f, 0x000000, .98f}});
			orange.gradient({{0.f, 0xFFD76A, 1.f}, {.3f, 0xFF9E08, 1.f}, {.5f, 0xC44A00, 1.f}, {.6f, 0xE65D00, 1.f}, {1.f, 0x7B2100, 1.f}});
		}
		static art& get()
		{
			static art* value = new art;
			return *value;
		}
	};
	// The renderer keeps an uploaded picture by the address of its image, so a decoded portrait is never freed: a new one at
	// the same address would be drawn with the old one's pixels.
	const image_info* thumbnail(const pbd::costume_select::card& card)
	{
		static std::map<std::vector<u8>, std::unique_ptr<image_info>> images;
		if (!card.picture)
			return nullptr;
		auto& image = images[*card.picture];
		if (!image)
			image = std::make_unique<image_info>(*card.picture);
		return drawable(image);
	}

	static font* caption_font()
	{
		static font* value = fontmgr::get(bold_font, 10);
		return value;
	}

	// One costume card of the panel, the focused one larger and with the orange bar. Returns its width.
	static f32 draw_card(layer& out, const fonts& type, const pbd::costume_panel::snapshot& view, std::size_t index, bool selected, f32 x)
	{
		const auto& card = view.cards[index];
		const f32 y = selected ? 98.f : 107.f, w = selected ? 106.f : 96.f, h = selected ? 178.f : 160.f;
		out.rect(layer::b_bars, rgb(view.side ? 0x102030 : 0x2A1416), x, y, w, h);
		outline(out, selected ? rgb(0xFF8E00) : rgb(0xC9C7C4, .55f), x, y, w, h);
		if (const auto* photo = thumbnail(card))
		{
			const bool mirror = pbd::picture_facing::mirrored(*card.picture, view.side);
			out.image(layer::b_bars, photo, white, x + 2.f, y + 2.f, x + w - 2.f, y + h - 26.f, mirror ? 1.f : 0.f, 0.f, mirror ? 0.f : 1.f, 1.f);
		}
		else
		{
			const auto number = utf8_to_u32string(std::to_string(card.slot ? *card.slot + 1 : index + 1));
			out.text(type.timer, rgb(0xFFFFFF, .22f), x + (w - text_width(type.timer, number) * 1.5f) / 2.f, y + 88.f, number, 1.5f, .18f);
		}
		if (selected)
			out.image(layer::b_bars, &art::get().orange, white, x, y + h - 26.f, x + w, y + h);
		else
			out.rect(layer::b_bars, rgb(0x000000, .82f), x, y + h - 22.f, w, 22.f);
		const auto name = utf8_to_u32string(pbd::costume_panel::label(card));
		out.text(caption_font(), white, x + (w - text_width(caption_font(), name)) / 2.f, baseline(caption_font(), y + h - 12.f), name);
		return w;
	}

	// Up to five cards around the focused one, a rule between the game's costumes and the custom ones.
	static void draw_cards(layer& out, const fonts& type, const pbd::costume_panel::snapshot& view, std::size_t focus, f32 x)
	{
		constexpr std::size_t shown = 5;
		const std::size_t last_first = view.cards.size() > shown ? view.cards.size() - shown : 0;
		const std::size_t first = focus > 2 ? std::min(focus - 2, last_first) : 0;
		for (std::size_t i = first; i < std::min(first + shown, view.cards.size()); ++i)
		{
			if (i > first && view.cards[i].slot && !view.cards[i - 1].slot)
			{
				out.rect(layer::b_lines, rgb(0xC9C7C4, .6f), x + 2.f, 110.f, 1.f, 150.f);
				x += 12.f;
			}
			x += draw_card(out, type, view, i, i == focus, x) + 8.f;
		}
	}

	// The open panel on the player's side of the screen.
	static void draw_panel(layer& out, const fonts& type, const pbd::costume_panel::snapshot& view)
	{
		const f32 x = view.side ? 650.f : 26.f, y = 16.f, w = 604.f;
		const auto focus = std::min<std::size_t>(view.focus, view.cards.size() - 1);
		const auto& chosen = view.cards[focus];
		out.rect(layer::b_under, rgb(0x000000, .9f), x, y, w * .74f, 30.f);
		out.text(type.title, white, x + 22.f, baseline(type.title, y + 15.f), U"PRESET", .8f, .18f);
		out.text(type.title, versus::player_color[view.side], x + 120.f, baseline(type.title, y + 15.f), view.side ? U"PLAYER 2" : U"PLAYER 1", .75f, .18f);
		out.image(layer::b_under, &art::get().panels[view.side], white, x, y + 30.f, x + w, 333.f);
		outline(out, rgb(0xC9C7C4), x, y + 30.f, w, 287.f);
		out.rect(layer::b_lines, white, x, y + 30.f, w, 3.f);
		const auto fighter = utf8_to_u32string(pbd::custom_files::fighter_of(chosen.look.row).name);
		out.text(type.timer, rgb(0x111111), x + 18.f, 81.f, fighter, 1.f, .18f);
		out.text(type.timer, rgb(0xF4F6F1), x + 17.f, 79.f, fighter, 1.f, .18f);
		draw_cards(out, type, view, focus, x + 18.f);
		out.rect(layer::b_lines, rgb(0xFFFFFF, .22f), x + 16.f, 290.f, w - 32.f, 1.f);
		out.text(type.title, white, x + 16.f, baseline(type.title, 309.f), utf8_to_u32string(pbd::costume_panel::label(chosen)), .8f, .18f);
		const auto position = utf8_to_u32string(std::to_string(focus + 1) + " / " + std::to_string(view.cards.size()));
		out.text(caption_font(), text_2, x + w - 16.f - text_width(caption_font(), position), baseline(caption_font(), 309.f), position);
	}

	void prepare()
	{
		art::get();
		caption_font()->preload(U'A');
	}

	void draw(layer& out, const atlas_ref& atlas, const fonts& type, const pbd::costume_panel::snapshot& view)
	{
		if (!view.visible || view.side > 1 || view.cards.empty())
			return;
		if (view.open)
		{
			out.fit_across(pbd::overlay_canvas::select_line);
			draw_panel(out, type, view);
		}
		const std::vector<prompt_item> prompts = view.open ?
		                                             std::vector<prompt_item>{{"{dpad:lr}", "Costume"}, {"{l1}/{r1}", "Default / Custom"}, {"{cross}", "Confirm"}, {"{circle}", "Back"}} :
		                                             std::vector<prompt_item>{{"{cross}", "Default 01"}, {"{square}", "Costumes"}, {"{triangle}", "Controller Setup"}};
		out.fit_across(pbd::overlay_canvas::foot_line);
		bar_scrim(out, 670.f);
		prompts_right(out, atlas, type.caption, 1236.f, control_bar::centre, prompts);
	}
} // namespace rsx::overlays::pbd_ui::costume
