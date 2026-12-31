#pragma once

// What the PROJECT BACKDASH overlays draw alike: text with button glyphs, the bands and toasts, the menus' panels and rows, the
// control bar's prompts and the command history.

#include "pbd_overlay_canvas.h"
#include "Emu/PBD/core/display/pbd_control_bar.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace rsx::overlays::pbd_ui
{
	// Text with {glyph} tokens. "{a}+{b}" is a chord and "{a}/{b}" a pair: the "+" and "/" between tokens are sprites.
	// Glyphs are vertically centred on centre_y. With no layer the run is only sized. "{held:a}" draws glyph a in the
	// held tint: a move list's held direction (a capital "D/F" in move notation). `rings`: Xbox face buttons in their colours.
	struct rich_style
	{
		font* f = nullptr;
		color4f color = text_1;
		f32 glyph_h = 16.f;
		color4f glyph_tint = white, held_tint = gold;
		bool rings = false;
	};

	f32 rich_text(layer* out, const atlas_ref& atlas, const rich_style& style, f32 x, f32 centre_y, std::string_view s);

	// The width of the ramp at each end of a band_strip.
	inline constexpr f32 band_ramp = 72.f;

	// A top-centre band: a content-sized opaque middle with fixed band_ramp ramps at both ends, drawn from the white ramp
	// image as three quads tinted with the layer's colour.
	void band_strip(layer& out, layer::bucket b, color4f tint, f32 left, f32 right, f32 y0, f32 y1);

	// Where a top-centre band around `content` units of text lies, its ramps included.
	struct band_span
	{
		f32 left = 0.f, right = 0.f;

		f32 text() const
		{
			return left + band_ramp;
		}
	};

	band_span centred_band(f32 content);

	// The dark band with a hairline along its top.
	void band_frame(layer& out, const band_span& at, f32 top, f32 bottom, f32 alpha = 1.f);

	// The toasts' band, y 156..190 (`drop` moves it down): the crimson edge along its foot marks a toast.
	void toast_frame(layer& out, const band_span& at, f32 drop = 0.f, f32 alpha = 1.f);

	// A 1-unit line around a box, inside its edges.
	void outline(layer& out, color4f c, f32 x, f32 y, f32 w, f32 h);

	// The Button Layout's selection, as the launcher marks a ruled row: the gold wash fading out to the right and the 2-unit gold
	// rule along the row's foot. Nothing in the row moves.
	void gold_selection(layer& out, f32 x, f32 y, f32 w, f32 h);

	// Crimson focus: glow ramps 10 units above and below, the bar image and the brighter 4-unit left stripe.
	void focus_bar(layer& out, f32 x, f32 y, f32 w, f32 h);

	// A solid 20-unit tag with 9 units of padding (the Practice control tag, the replay take-control badge). x is the
	// left edge, or the right edge when right_aligned. Returns the drawn width.
	f32 tag(layer& out, font* f, color4f fill, color4f ink, f32 x, bool right_aligned, f32 top, std::u32string_view text);

	namespace control_bar = pbd::control_bar;

	// The shade under a control bar. The bars of the character select stand lower than the menus' and start theirs at `top`.
	void bar_scrim(layer& out, f32 top = control_bar::top);

	struct prompt_item
	{
		std::string_view keys;
		std::string_view label;
	};

	// A control bar's prompts: icon groups and labels from the left edge, dropping groups that would pass the right limit. An
	// item has `keys` and a `label`; one with a `badge` above 0 shows that count on a gold tag after its label. placed(i, x, w)
	// receives the span of every group drawn, so pointer targets come from the same measurement as the drawing.
	template <typename Items, typename Placed>
	void prompt_bar(layer& out, const atlas_ref& atlas, font* f, f32 x, f32 centre_y, f32 right_limit, const Items& items, Placed&& placed)
	{
		const rich_style keys{f, text_1, 16.f};
		f32 cursor = x;
		bool first = true;
		usz index = 0;
		for (const auto& item : items)
		{
			const auto label = utf8_to_u32string(item.label);
			std::u32string badge;
			if constexpr (requires { item.badge; })
				if (item.badge)
					badge = utf8_to_u32string(std::to_string(item.badge));
			const f32 label_w = text_width(f, label);
			const f32 badge_w = badge.empty() ? 0.f : 6.f + text_width(f, badge) + 18.f;
			const f32 width = rich_text(nullptr, atlas, keys, 0.f, centre_y, item.keys) + 7.f + label_w + badge_w;
			const f32 at = first ? cursor : cursor + 26.f;
			if (at + width > right_limit)
				break;
			const f32 k = rich_text(&out, atlas, keys, at, centre_y, item.keys);
			out.text(f, text_1, at + k + 7.f, baseline(f, centre_y), label);
			if (!badge.empty())
				tag(out, f, gold, rgb(0x0B0304), at + k + 7.f + label_w + 6.f, false, centre_y - 10.f, badge);
			placed(index++, at, width);
			cursor = at + width;
			first = false;
		}
	}

	template <typename Items>
	void prompt_bar(layer& out, const atlas_ref& atlas, font* f, f32 x, f32 centre_y, f32 right_limit, const Items& items)
	{
		prompt_bar(out, atlas, f, x, centre_y, right_limit, items, [](usz, f32, f32) {});
	}

	// The prompts, right-aligned on a line: sized first, then drawn.
	template <typename Items>
	void prompts_right(layer& out, const atlas_ref& atlas, font* f, f32 right, f32 centre, const Items& items)
	{
		const rich_style keys{f, text_1, 16.f};
		f32 width = 0.f;
		for (usz i = 0; i < items.size(); ++i)
			width += (i ? 26.f : 0.f) + rich_text(nullptr, atlas, keys, 0.f, centre, items[i].keys) + 7.f + text_width(f, utf8_to_u32string(items[i].label));
		prompt_bar(out, atlas, f, right - width, centre, right + 1.f, items);
	}

	// Label colour of a row or dialog option: white on the focus bar, dimmed when unavailable.
	inline color4f label_color(bool enabled, bool focus)
	{
		return enabled ? (focus ? white : text_2) : (focus ? rgb(0xFFFFFF, .66f) : rgb(0x8A9C9C, .7f));
	}

	// Dialog frame: panel fill, a 1-unit outline on all sides and the dark crimson 2-unit bottom edge.
	void dialog_frame(layer& out, f32 x, f32 y, f32 w, f32 h);

	// A 28-unit dialog option: row bar, the focus bar when focused, label centred on the bar.
	void option_bar(layer& out, font* f, f32 x, f32 top, f32 w, std::u32string_view text, bool focus, bool enabled = true);

	// A toast of one line of text.
	void toast_band(layer& out, font* f, std::u32string_view text);

	// One line of text on a band under the game's timer (y 92..126): a replay's fast-forward, a notice while spectating.
	void message_band(layer& out, font* f, std::u32string_view text, f32 alpha = 1.f);

	// The longest prefix of text that fits max_w, ending in an ellipsis when cut.
	std::u32string fit_text(font* f, std::u32string_view text, f32 max_w);

	// Greedy wrap at spaces (or mid-word when a word alone is too wide). The first line may be narrower than the rest; the
	// last allowed line ends in an ellipsis when text remains. Returns the number of lines written.
	usz wrap_text(font* f, std::u32string_view text, f32 first_w, f32 rest_w, std::u32string* lines, usz max_lines);

	// The Practice panel frame: the panel fill, a 1-unit top hairline at y0 and the 2-unit dark crimson edge ending at y1; no
	// side edges.
	void panel_frame(layer& out, f32 x0, f32 y0, f32 x1, f32 y1);

	// Behind a pause menu: the game under a 55% dim, and the shade that keeps the help line and the control bar legible. What
	// the layer draws next is placed as the menu is.
	void menu_background(layer& out);

	// A pause menu's panel as wide as the control bar, its title over a rule.
	void menu_panel(layer& out, const fonts& type, std::u32string_view title);

	// The rule between the menu's left column and its rows.
	void menu_column_rule(layer& out);

	// A row of a pause menu's list: its label on the row's bar, or on the focus bar. The row whose options are open keeps a white
	// label and a gold underline up to the option stack.
	void menu_row(layer& out, const fonts& type, f32 top, std::string_view label, bool enabled, bool focus, bool open = false);

	// The panel of a row's open options: a hairline above it and the crimson edge below.
	void option_stack(layer& out, f32 top, f32 height);

	// The help line above the control bar: aqua text with glyph tokens from the bar's left edge, centred on y 647, over a faint
	// underline as wide as the text. `rings`: Xbox face buttons in their colours, as the Button Layout draws them.
	void help_line(layer& chrome, const atlas_ref& atlas, const fonts& type, std::string_view help, bool rings = false);

	// The arrows by row and column: up, the middle and down; left, the middle and right.
	inline constexpr std::array<std::array<u8, 3>, 3> direction_arrows{{{pbd::glyphs::arrow_ul, pbd::glyphs::arrow_u, pbd::glyphs::arrow_ur},
		{pbd::glyphs::arrow_l, pbd::glyphs::arrow_n, pbd::glyphs::arrow_r},
		{pbd::glyphs::arrow_dl, pbd::glyphs::arrow_d, pbd::glyphs::arrow_dr}}};
	// The row or column of a held direction: `before` is up or left, `after` down or right. Opposite directions cancel.
	inline usz direction_cell(bool before, bool after)
	{
		if (before == after)
			return 1;
		return before ? 0 : 2;
	}

	// Command history column (Practice, Replay and spectator Analyze): no panel, newest row on top, rows centred on
	// y 166 + 22n. A row is the outlined arrow (the neutral glyph when no direction is held), the attack-button cluster when
	// buttons are held and the held-frame count right-aligned in outlined atlas digits, over a light rule with a brighter
	// tab under the count. All three views pass screen-direction masks; opposite directions cancel.
	struct history_row
	{
		u16 mask = 0;
		u32 frames = 0;
		color4f count_tint = white;
	};

	// The attack buttons as the face buttons of the controller the player holds: each held attack lit at the button pressed
	// for it, in that button's colour. Off, the column keeps its white diamond.
	struct face_diamond
	{
		bool on = false;
		std::array<u8, 4> position{};    // per attack 1-4: 0 left, 1 top, 2 bottom, 3 right
		std::array<color4f, 4> colour{}; // per position
	};

	face_diamond face_diamond_for(const pbd::controllers::display& device);

	inline constexpr u32 history_max_rows = 20;

	template <typename Row>
	void history_column(layer& out, const atlas_ref& atlas, usz side, u32 count, Row&& row, const face_diamond& faces = {})
	{
		const f32 x0 = side ? 1132.f : 34.f, x1 = x0 + 120.f;
		const f32 arrow_x = side ? 1197.f : 99.f, cluster_x = side ? 1217.f : 119.f, count_right = side ? 1250.f : 152.f;
		count = std::min(count, history_max_rows);
		for (u32 i = 0; i < count; i++)
		{
			const history_row entry = row(i);
			const f32 cy = 166.f + 22.f * i;
			out.rect(layer::b_lines, rgb(0xE9EEED, .55f), x0, cy + 10.f, x1 - x0, 1.f);
			out.rect(layer::b_lines, rgb(0x0B0304, .5f), x0, cy + 11.f, x1 - x0, 1.f);
			out.rect(layer::b_lines, rgb(0xE9EEED, .92f), count_right - 24.f, cy + 9.f, x1 - count_right + 24.f, 2.f);
			const u16 mask = entry.mask;
			const usz v = direction_cell(mask & pbd::pad_bits::up, mask & pbd::pad_bits::down);
			const usz h = direction_cell(mask & pbd::pad_bits::left, mask & pbd::pad_bits::right);
			out.sprite(atlas, direction_arrows[v][h], arrow_x - 9.f, cy - 9.f);
			const u32 buttons = ((mask & pbd::pad_bits::square) ? 1u : 0u) | ((mask & pbd::pad_bits::triangle) ? 2u : 0u) |
			                    ((mask & pbd::pad_bits::cross) ? 4u : 0u) | ((mask & pbd::pad_bits::circle) ? 8u : 0u);
			if (buttons && !faces.on)
				out.sprite(atlas, pbd::glyphs::cluster_0 + buttons, cluster_x - 9.f, cy - 9.f);
			else if (buttons)
			{
				// The idle diamond, then every held attack's dark rim, then the buttons over them. limb_dot is a white disc of
				// radius 3.6 in an 8-unit cell: drawn 8.44 units tall it is the rim (radius 3.8), 6.89 tall the button (3.1),
				// the sizes of the white diamond's lit dots.
				static constexpr std::array<std::array<f32, 2>, 4> spot{{{-5.1f, 0.f}, {0.f, -5.1f}, {0.f, 5.1f}, {5.1f, 0.f}}};
				constexpr f32 rim = 8.f * 3.8f / 3.6f, dot = 8.f * 3.1f / 3.6f;
				out.sprite(atlas, pbd::glyphs::cluster_0, cluster_x - 9.f, cy - 9.f);
				for (const f32 size : {rim, dot})
					for (u32 b = 0; b < 4; b++)
						if (buttons & (1u << b))
						{
							const auto at = faces.position[b];
							out.sprite(atlas, pbd::glyphs::limb_dot, cluster_x + spot[at][0] - size / 2.f, cy + spot[at][1] - size / 2.f, size,
								size == rim ? rgb(0x14191B) : faces.colour[at]);
						}
			}
			const std::string digits = std::to_string(std::min<u32>(entry.frames, 999));
			for (usz k = 0; k < digits.size(); k++)
			{
				const f32 cell = count_right - 7.f * (digits.size() - k) - 1.f;
				out.sprite(atlas, pbd::glyphs::digit_0 + (digits[k] - '0'), cell, cy - 8.f, 0.f, entry.count_tint);
			}
		}
	}
} // namespace rsx::overlays::pbd_ui
