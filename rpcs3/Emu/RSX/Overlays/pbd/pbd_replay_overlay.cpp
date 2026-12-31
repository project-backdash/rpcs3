#include "stdafx.h"
#include "pbd_overlays.h"
#include "pbd_overlay_drawing.h"
#include "pbd_score_strip_drawing.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_menu.h"
#include "Emu/System.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string>

// A replay viewer's whole HUD: the score strip, both histories and Frame Data, the take-control tag, the viewer's menu, and
// the control bar with the replay's state or the leave countdown at its right.

namespace rsx
{
	namespace overlays
	{
		namespace viewer = pbd::replay_viewer;
		using namespace pbd_ui;

		void pbd_replay_overlay::init()
		{
			// The fonts, glyphs and score strip are packed here rather than on the present thread's first frame.
			pbd_ui::preload_fonts();
			pbd_ui::assets::get();
			pbd_ui::score_strip::preload();
		}

		struct replay_drawing
		{
			const pbd::live_stats::snapshot& snap;
			const viewer::snapshot& view;
			const fonts& type;
			atlas_ref atlas;
			std::array<viewer::pointer_rectangle, 12> areas{};
			u32 area_count = 0;

			// A control's pointer target, where the layer that draws it is placed.
			void area(const layer& drawn, f32 x, f32 y, f32 w, f32 h, u32 row)
			{
				const auto& at = drawn.placed();
				x = at.x(x);
				y = at.y(y);
				w *= at.scale;
				h *= at.scale;
				if (area_count < areas.size())
					areas[area_count++] = {static_cast<s32>(std::lround(x)), static_cast<s32>(std::lround(y)), static_cast<s32>(std::lround(w)), static_cast<s32>(std::lround(h)), row};
			}

			void replay_history(layer& hud) const
			{
				hud.fit_across(pbd::overlay_canvas::history_line);
				// The attack buttons as the viewer's own controller shows them.
				const auto faces = face_diamond_for(pbd::controllers::read_display());
				for (usz side = 0; side < 2; side++)
				{
					if (!view.history_shown[side])
						continue;
					const auto& rows = view.history[side];
					u32 count = 0;
					while (count < rows.size() && rows[count].held)
						count++;
					history_column(hud, atlas, side, count, [&](u32 i)
						{
							return history_row{rows[i].input, rows[i].held};
						},
						faces);
				}
			}

			void replay_frames(layer& hud) const
			{
				if (!view.frame_panel || !view.fighting || view.fast)
					return;
				hud.fit_across(pbd::overlay_canvas::readout_line);
				const auto picture = pbd::display_shape::requested();
				for (usz side = 0; side < 2; ++side)
				{
					const auto placed = pbd::practice::place_panels(side, view.history_shown[side], false, true, pbd::practice::replay_bottom(picture), picture);
					const auto lines = pbd::practice::frame_data_text(view.fighters[side]);
					pbd_panel(hud, type.caption, *placed.frame_data, lines);
				}
			}

			void replay_badge(layer& hud) const
			{
				const auto badge = viewer::badge_text(view);
				if (badge.empty())
					return;
				// Take-control tag above the controlled side's history: crimson while you control it, slate while armed.
				const bool right_side = view.port == 2;
				const bool active = view.takeover == pbd::replay_takeover::phase::controlling;
				hud.fit_across(pbd::overlay_canvas::history_line);
				const f32 anchor = right_side ? 1252.f : 34.f, top = pbd::practice::control_tag_top(pbd::display_shape::requested());
				const auto text = utf8_to_u32string(badge);
				const f32 w = pbd_ui::tag(hud, type.caption, active ? crimson : rgb(0x2A3134, .82f), active ? white : text_1, anchor, right_side, top, text);
				if (!active)
					outline(hud, rgb(0xAEBDBD, .6f), right_side ? anchor - w : anchor, top, w, 20.f);
			}

			void replay_playback(layer& hud, bool paused_mark) const
			{
				if (view.fast)
				{
					// Fast-forward: a top-centre band in place of the playback controls.
					hud.fit_across(pbd::overlay_canvas::watch_line);
					message_band(hud, type.caption, utf8_to_u32string(viewer::status_line(view)));
				}
				else if (view.paused && paused_mark)
				{
					// Paused mark, bottom centre: two bars on a translucent square.
					hud.fit_across(pbd::overlay_canvas::readout_line);
					hud.rect(layer::b_under, rgb(0x0B0304, .55f), 618.f, 584.f, 44.f, 44.f);
					hud.rect(layer::b_bars, white, 630.f, 596.f, 6.f, 20.f);
					hud.rect(layer::b_bars, white, 644.f, 596.f, 6.f, 20.f);
				}
			}

			void replay_dialog(layer& menu, const viewer::menu_view& layout)
			{
				// Confirm dialog: the question, optional body lines, then one option bar per choice.
				u32 lines = 0;
				while (lines < layout.lines.size() && !layout.lines[lines].empty())
					lines++;
				constexpr f32 x = 380.f, w = 520.f;
				const f32 options_top = 82.f + 24.f * lines;
				const f32 h = options_top + 30.f * layout.count + 20.f;
				const f32 y = std::round(360.f - h / 2.f);
				dialog_frame(menu, x, y, w, h);
				const auto message = utf8_to_u32string(layout.title);
				menu.text(type.label, text_1, 640.f - text_width(type.label, message) / 2.f, baseline(type.label, y + 42.f), message);
				for (u32 i = 0; i < lines; i++)
				{
					const auto line = utf8_to_u32string(layout.lines[i]);
					menu.text(type.body, text_2, 640.f - text_width(type.body, line) / 2.f, baseline(type.body, y + 70.f + 24.f * i), line);
				}
				for (u32 i = 0; i < layout.count; i++)
				{
					const f32 top = y + options_top + 30.f * i;
					option_bar(menu, type.label, x + 1.f, top, w - 2.f, utf8_to_u32string(layout.rows[i].label), i == layout.focus);
					area(menu, x + 1.f, top, w - 2.f, 28.f, i);
				}
			}

			void replay_list(layer& menu, const viewer::menu_view& layout)
			{
				// One-column options panel: title strip, then rows on a 30-unit pitch with the value centred in the value column
				// (defaults in aqua). A page without rows shows its note instead.
				constexpr f32 x = 340.f, w = 600.f, value_centre = x + w - 112.f;
				const f32 h = 48.f + 30.f * std::max<u32>(layout.count, 1) + 10.f;
				const f32 y = std::round(340.f - h / 2.f);
				panel_frame(menu, x, y, x + w, y + h);
				menu.rect(layer::b_lines, hairline, x, y + 40.f, w, 1.f);
				menu.text(type.title, text_1, x + 15.f, baseline(type.title, y + 20.f), utf8_to_u32string(layout.title));
				if (!layout.note.empty())
					menu.text(type.body, text_3, x + 31.f, baseline(type.body, y + 62.f), utf8_to_u32string(layout.note));
				for (u32 i = 0; i < layout.count; i++)
				{
					const auto& row = layout.rows[i];
					const u32 choice = layout.first + i;
					const f32 top = y + 48.f + 30.f * i;
					const bool focus = choice == layout.focus;
					menu.rect(layer::b_bars, row_bar, x + 12.f, top, w - 24.f, 28.f);
					if (focus)
						focus_bar(menu, x + 12.f, top, w - 24.f, 28.f);
					menu.text(type.label, label_color(true, focus), x + 31.f, baseline(type.label, top + 14.f), utf8_to_u32string(row.label));
					if (!row.value.empty())
					{
						const auto value = utf8_to_u32string(row.value);
						const color4f ink = row.value_tone == viewer::tone::default_value ? aqua : text_1;
						menu.text(type.label, ink, value_centre - text_width(type.label, value) / 2.f, baseline(type.label, top + 14.f), value);
					}
					area(menu, x + 12.f, top, w - 24.f, 28.f, choice);
				}
			}

			// The readout at the bottom right: the leave countdown during a hold, otherwise the replay's state. Its left edge.
			f32 replay_readout(layer& chrome, bool leave_only) const
			{
				const std::string readout = snap.leave_hold_ms ? pbd_leave_words(snap) : view.fast || leave_only ? std::string{} :
				                                                                                                   viewer::status_line(view);
				const rich_style readout_style{type.caption, snap.leave_hold_ms ? text_1 : text_2, 16.f};
				const f32 readout_w = readout.empty() ? 0.f : rich_text(nullptr, atlas, readout_style, 0.f, control_bar::centre, readout);
				const f32 readout_x = std::round(control_bar::right - readout_w);
				if (readout.empty())
					return control_bar::right + 26.f;
				rich_text(&chrome, atlas, readout_style, readout_x, control_bar::centre, readout);
				pbd_leave_progress(chrome, snap, readout_x, readout_w, control_bar::centre);
				return readout_x;
			}

			void replay_chrome(layer& chrome, const viewer::menu_view& layout)
			{
				// Control bar on the bottom scrim, the help line above it, and the replay readout (or the leave countdown) at the right.
				bar_scrim(chrome);
				help_line(chrome, atlas, type, viewer::help_line(view, layout));
				const f32 readout_x = replay_readout(chrome, false);
				const auto bar = viewer::prompts(view, layout);
				prompt_bar(chrome, atlas, type.caption, control_bar::left, control_bar::centre, readout_x - 26.f,
					std::span(bar.items).first(bar.count), [&](usz i, f32 at, f32 width)
					{
						if (bar.items[i].pointer != viewer::pointer_none)
							area(chrome, at, control_bar::centre - 12.f, width, 24.f, bar.items[i].pointer);
					});
			}

			void replay_hud(compiled_resource& compiled)
			{
				// The view is read once, so every layer of this frame agrees (pbd_watch_view.h).
				namespace hud_view = pbd::watch_view;
				const bool broadcast = pbd::spectator::broadcast_active(static_cast<u64>(Emu.GetEmulationIdentifier()));
				const auto shown = hud_view::effective(hud_view::current(), hud_view::applies(true, false, broadcast));
				const auto layout = viewer::menu_layout(view);
				const auto parts = viewer::parts(view, layout, shown, snap.leave_hold_ms != 0);
				layer hud, menu, chrome;
				hud.fit_across(pbd::overlay_canvas::head_line);
				menu.fit_across(pbd::overlay_canvas::menu_line);
				chrome.fit_across(pbd::overlay_canvas::foot_line);
				if (parts.strip)
					pbd_ui::score_strip::draw(hud, view.strip);
				if (parts.history)
				{
					replay_history(hud);
					replay_frames(hud);
				}
				replay_badge(hud);
				replay_playback(hud, parts.paused);
				if (layout.kind != viewer::menu_view::shape::none)
					menu.shade(layer::b_under, rgb(0x000000, .55f));
				if (layout.kind == viewer::menu_view::shape::dialog)
					replay_dialog(menu, layout);
				else if (layout.kind == viewer::menu_view::shape::list)
					replay_list(menu, layout);
				if (parts.bar)
					replay_chrome(chrome, layout);
				else
				{
					if (parts.help)
						help_line(chrome, atlas, type, viewer::help_line(view, layout));
					if (parts.leave)
						replay_readout(chrome, true);
				}
				viewer::pointer_ui.publish(view, areas, area_count, !parts.bar);
				hud.flush(compiled);
				menu.flush(compiled);
				chrome.flush(compiled);
			}
		};

		// The renderer asks for every overlay's commands on each composited frame, a paused replay's too, so each one shows the
		// viewer's newest menu and publishes where its rows lie.
		compiled_resource pbd_replay_overlay::get_compiled()
		{
			compiled_resource compiled;
			const auto view = viewer::presentation.load();
			// While spectating, the spectator overlay owns the screen.
			if (!view.enabled || Emu.IsStopped() || pbd::spectator::active(static_cast<u64>(Emu.GetEmulationIdentifier())))
				return compiled;
			const auto snap = pbd::live_stats::load();
			if (!snap.generation || snap.end_reason)
				return compiled;
			static const fonts type = preload_fonts();
			replay_drawing draw{snap, view, type, atlas_ref::pick(m_output_scale * fitted_scale(), pbd_xbox_glyphs())};
			draw.replay_hud(compiled);
			return compiled;
		}
	} // namespace overlays
} // namespace rsx
