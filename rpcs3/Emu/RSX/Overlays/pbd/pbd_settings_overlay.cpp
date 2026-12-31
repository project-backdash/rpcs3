#include "stdafx.h"
#include "pbd_overlays.h"
#include "pbd_overlay_drawing.h"
#include "pbd_button_layout_drawing.h"
#include "pbd_versus_drawing.h"
#include "pbd_notice_drawing.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"
#include "pbd_clip_drawing.h"
#include "Emu/PBD/core/input/pbd_controller_takeover.h"
#include "Emu/PBD/core/match/pbd_player_seats.h"
#include "Emu/PBD/core/match/pbd_spectator_presentation.h"
#include "Emu/System.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <algorithm>
#include <cmath>
#include <string_view>

// The in-game Settings menu, and the notices it shows while closed.

namespace rsx
{
	namespace overlays
	{
		void pbd_settings_overlay::init()
		{
			// Fonts and the glyph atlas are prepared here, off the present thread's first menu frame.
			pbd_ui::preload_fonts();
			pbd_ui::assets::get();
			m_compiled.clear();
			m_revision = 0;
			m_practice = pbd::practice::requested();
			visible = false;
		}

		void pbd_settings_overlay::update(u64)
		{
			// Called once per composed frame. The game window asks for UI-only flips only while frames stop arriving here.
			pbd::settings_menu::composed_ms().store(pbd::steady_ms(), std::memory_order_relaxed);
		}

		compiled_resource pbd_settings_overlay::get_compiled()
		{
			// Rebuilt here rather than in update(), which the renderer calls after drawing: a choice shows on the next frame.
			if (Emu.IsStopped() || pbd::spectator::broadcast_active(static_cast<u64>(Emu.GetEmulationIdentifier())))
			{
				visible = false;
				m_revision = 0;
				return {};
			}
			if (!pbd::settings_menu::shown())
			{
				m_revision = 0;
				const auto notice = m_practice ? compiled_resource{} : notices();
				visible = !notice.draw_commands.empty();
				return notice;
			}
			const auto view = pbd::settings_menu::load();
			visible = view.open;
			if (!view.open)
				return {};
			// The clip keys follow the device in use and the player's Clips settings.
			const auto legend = pbd::clips::hud::legend_for(pbd::clips::hud::load(), pbd::controllers::read_display());
			const auto connection = pbd::settings_menu::connection(view, pbd::live_stats::load());
			const u64 text_revision = font::text_revision();
			const u64 prompt_revision = pbd::controllers::display_revision();
			if (view.revision != m_revision || prompt_revision != m_prompt_revision || text_revision != m_text_revision || m_compiled_scale != m_output_scale ||
				legend != m_legend || connection != m_connection)
			{
				m_revision = view.revision;
				m_text_revision = text_revision;
				m_prompt_revision = prompt_revision;
				m_compiled_scale = m_output_scale;
				m_legend = legend;
				m_connection = connection;
				refresh(view);
			}
			return m_compiled;
		}

		// Offline play's question which player a controller is (pbd_player_seats.h): over the game dimmed, the controller's
		// name, Player 1 and Player 2 with the controller each has now, and its Button setup.
		static void seats_question(pbd_ui::layer& out, const pbd_ui::fonts& type, const pbd_ui::atlas_ref& atlas, const pbd::controllers::seats::view& seats)
		{
			using namespace pbd_ui;
			const auto& q = seats.question;
			constexpr f32 x = 360.f, y = 214.f, w = 560.f, h = 272.f, pad = 24.f, gap = 16.f;
			out.fit_across(pbd::overlay_canvas::menu_line);
			out.shade(layer::b_under, rgb(0x000000, .45f));
			dialog_frame(out, x, y, w, h);
			out.text(type.title, text_1, x + pad, baseline(type.title, y + 30.f), U"PLAYERS");
			out.text(type.label, aqua, x + pad, baseline(type.label, y + 62.f), fit_text(type.label, utf8_to_u32string(q.name), w - 2.f * pad));
			const f32 box_w = (w - 2.f * pad - gap) / 2.f, box_top = y + 86.f, box_h = 64.f;
			for (unsigned i = 0; i < pbd::controllers::seats::players; ++i)
			{
				const f32 box_x = x + pad + static_cast<f32>(i) * (box_w + gap);
				const bool focus = !q.setup_focused && q.player == i;
				out.rect(layer::b_bars, row_bar, box_x, box_top, box_w, box_h);
				if (focus)
					focus_bar(out, box_x, box_top, box_w, box_h);
				out.text(type.label, label_color(true, focus), box_x + 14.f, baseline(type.label, box_top + 20.f), i ? U"PLAYER 2" : U"PLAYER 1");
				const auto& now = seats.names[i];
				const auto holder = now.empty() ? std::u32string(U"No controller") : utf8_to_u32string(now);
				out.text(type.caption, focus ? rgb(0xFFFFFF, .75f) : text_3, box_x + 14.f, baseline(type.caption, box_top + 44.f),
					fit_text(type.caption, holder, box_w - 28.f));
			}
			option_bar(out, type.label, x + pad, y + 168.f, w - 2.f * pad, U"Button setup", q.setup_focused);
			const std::vector<prompt_item> prompts{{"{dpad:lr}", "Player"}, {"{dpad:ud}", "Button setup"}, {"{cross}", "Confirm"}, {"{circle}", "Cancel"}};
			prompt_bar(out, atlas, type.caption, x + pad, y + h - 26.f, x + w - pad, prompts);
		}

		compiled_resource pbd_settings_overlay::notices()
		{
			using namespace pbd_ui;
			if (pbd::session_mode::customize())
				return {};
			// A controller takeover's toast and offline play's player question and Versus layer
			// (pbd_versus.h), rebuilt only when one of them changes.
			const u64 now = pbd::steady_ms();
			const auto notice = pbd::controller_takeover::current();
			// A clip toast takes the same slot while it shows (pbd_clip_overlay), and the Versus banner's with it.
			const bool clip_toast = pbd::clips::hud::toast_showing(pbd::steady_ms());
			const bool toast = !notice.text.empty() && now < notice.until_ms && !clip_toast;
			const auto seats = pbd::controllers::seats::read();
			const bool asking = seats.question.open;
			auto [versus, versus_revision] = pbd::versus::read();
			if (clip_toast)
				versus.banner.clear();
			const bool playing_versus = versus.visible();
			if (!toast && !asking && !playing_versus)
				return {};
			const u64 key = toast ? notice.serial : 0;
			const u64 seats_revision = asking ? seats.revision : 0;
			const u64 shown_versus = playing_versus ? versus_revision : 0;
			const u64 text_revision = font::text_revision();
			const u64 prompt_revision = pbd::controllers::display_revision();
			const f32 scale = m_output_scale * fitted_scale();
			if (scale != m_notice_scale || prompt_revision != m_notice_prompt_revision || text_revision != m_notice_text_revision || key != m_notice_key ||
				seats_revision != m_seats_revision || shown_versus != m_versus_revision || clip_toast != m_clip_toast)
			{
				m_notice_scale = scale;
				m_notice_text_revision = text_revision;
				m_notice_prompt_revision = prompt_revision;
				m_notice_key = key;
				m_seats_revision = seats_revision;
				m_versus_revision = shown_versus;
				m_clip_toast = clip_toast;
				static const fonts type = preload_fonts();
				// The Versus layer is flushed first, so the player question draws whole over its panels.
				layer under, out;
				const auto atlas = atlas_ref::pick(scale, pbd_xbox_glyphs());
				if (playing_versus)
					pbd_ui::versus::draw(under, atlas, atlas_ref::pick(scale * 1.5f, atlas.xbox), type, versus);
				if (asking)
					seats_question(out, type, atlas, seats);
				if (toast)
				{
					out.fit_across(pbd::overlay_canvas::toast_line);
					toast_band(out, type.caption, utf8_to_u32string(notice.text));
				}
				m_notice_compiled.clear();
				under.flush(m_notice_compiled);
				out.flush(m_notice_compiled);
			}
			return m_notice_compiled;
		}

		namespace menu = pbd::settings_menu;
		using namespace pbd_ui;

		struct settings_drawing
		{
			const menu::view& view;
			const fonts& type;
			atlas_ref atlas;
			f32 output_scale;
			const pbd::clips::hud::legend& clips;
			const menu::connection_line& connection;
			layer out, dropdown_layer, chrome;

			void background()
			{
				menu_background(out);
				menu_panel(out, type, view.top ? U"MENU" : view.controls ? U"CONTROLS" :
																		   U"SETTINGS");
				menu_column_rule(out);
				const auto run = utf8_to_u32string(menu::run_text(view.run));
				out.text(type.caption, text_3, 1209.f - text_width(type.caption, run), baseline(type.caption, 132.f), run);
			}

			void top_rows()
			{
				// The top level: the pause menu's rows in the list column, the two that end this run set apart below. The left
				// column says what those two do to the run in view.
				std::array<std::u32string, 5> lines{};
				const usz count = wrap_text(type.body, utf8_to_u32string(menu::leave_note(view.run)), 300.f, 300.f, lines.data(), lines.size());
				for (usz i = 0; i < count; ++i)
					out.text(type.body, text_2, 71.f, baseline(type.body, 176.f + 22.f * static_cast<f32>(i)), lines[i]);
				const rich_style note{type.body, text_3, 16.f};
				rich_text(&out, atlas, note, 71.f, 176.f + 22.f * static_cast<f32>(count) + 16.f, "{circle} or Esc returns to the game.");
				const u32 rows = static_cast<u32>(view.entries.size());
				const u32 focus = rows ? std::min(view.top_focus, rows - 1) : 0;
				for (u32 i = 0; i < rows; ++i)
				{
					const f32 top = menu::entry_top(i, rows);
					const bool focused = i == focus;
					// Once Return to Launcher or Exit Game is chosen the other rows dim: the menu takes no more input.
					menu_row(out, type, top, view.entries[i], !view.leaving || focused, focused);
				}
			}

			void controls_help()
			{
				// One rich_text per line: a glyph after a line break in one run would be placed after the whole run's width.
				const rich_style note{type.body, text_2, 16.f};
				constexpr std::array<std::string_view, 5> lines{"Choose an action, then press", "the button you want for it.", "",
					"{dpad:lr} changes the controller.", "{circle} goes back."};
				for (usz i = 0; i < lines.size(); ++i)
					rich_text(&out, atlas, note, 71.f, 176.f + 22.f * static_cast<f32>(i), lines[i]);
				// In a two-PC set, the connection's route and frames, which the fight no longer shows.
				if (!connection.text.empty())
					rich_text(&out, atlas, {type.body, text_1, 16.f}, 71.f, 176.f + 22.f * static_cast<f32>(lines.size() + 1), connection.text);
			}

			void timing_legend()
			{
				// Left column: when each kind of change takes effect, in the words of the rows' tags.
				f32 y = 176.f;
				out.text(type.label, text_1, 71.f, baseline(type.label, y), U"When changes apply");
				y += 34.f;
				for (const auto when : {menu::timing::now, menu::timing::on_close, menu::timing::next_session})
				{
					out.text(type.caption, aqua, 71.f, baseline(type.caption, y), utf8_to_u32string(menu::timing_text(when)));
					out.text(type.body, text_2, 71.f, baseline(type.body, y + 22.f), utf8_to_u32string(menu::rows_applying(when)));
					y += 54.f;
				}
				const rich_style note{type.body, text_3, 16.f};
				rich_text(&out, atlas, note, 71.f, y + 8.f, view.has_top ? "{circle} or Esc goes back to the menu." : "{circle} or Esc closes Settings.");
			}

			// The label, the tag saying when a change applies (gold while one waits), and the value centred in the value column.
			void settings_row(u32 i, u32 focus)
			{
				const auto& row = view.rows[i];
				const f32 top = menu::row_top(i, view.row_count);
				const bool parent = view.dropdown && i == focus;
				const bool focused = i == focus && !view.dropdown;
				menu_row(out, type, top, row.label, true, focused, parent);
				const auto when = menu::timing_text(row.when, row.pending);
				if (!when.empty())
				{
					const color4f tag_color = row.pending ? gold : focused ? rgb(0xFFFFFF, .75f) :
					                                                         text_3;
					out.text(type.caption, tag_color, menu::timing_x, baseline(type.caption, top + 14.f), utf8_to_u32string(when));
				}
				if (!row.value.empty())
				{
					const auto value = fit_text(type.label, utf8_to_u32string(row.value), menu::value_width);
					out.text(type.label, focused || parent ? white : text_1, std::round(menu::value_centre - text_width(type.label, value) / 2.f),
						baseline(type.label, top + 14.f), value);
				}
				if (focused && !view.online && static_cast<menu::row>(i) == menu::row::volume)
				{
					// The focused Volume row carries its < and > (Left/Right, or a click on either).
					const auto left = menu::stepper_rect(false), right = menu::stepper_rect(true);
					out.sprite(atlas, pbd::glyphs::chevron_l, left.x + (left.w - 7.f) / 2.f, top + 8.f);
					out.sprite(atlas, pbd::glyphs::chevron_r, right.x + (right.w - 7.f) / 2.f, top + 8.f);
				}
			}

			void settings_rows()
			{
				const u32 focus = std::min(view.focus, view.row_count - 1);
				for (u32 i = 0; i < view.row_count; ++i)
					settings_row(i, focus);
			}

			void controls_rows()
			{
				const u32 focus = std::min(view.focus, view.row_count - 1);
				const auto large = atlas_ref::pick(output_scale * pbd_ui::button_layout::glyph_h / 16.f, atlas.xbox);
				pbd_ui::button_layout::draw(out, atlas, large, type, view, focus);
			}

			void dropdown()
			{
				// Option stack at the value column, overhanging the panel's right edge, as in the Practice menu: the option in effect
				// in aqua, the highlighted one on the focus bar.
				const u32 count = static_cast<u32>(std::min(view.options.size(), menu::max_options));
				const f32 height = menu::option_pitch * count;
				const f32 stack = view.stack_top;
				constexpr f32 left = pbd::practice::menu_stack_left, width = pbd::practice::menu_stack_width;
				option_stack(dropdown_layer, stack, height);
				for (u32 j = 0; j < count; ++j)
				{
					const f32 top = stack + menu::option_pitch * j;
					const bool focused = j == view.option_focus;
					const bool current = j == view.option_current;
					if (focused)
						focus_bar(dropdown_layer, left, top, width, menu::option_pitch);
					const auto label = fit_text(type.label, utf8_to_u32string(view.options[j].label), width - 110.f);
					dropdown_layer.text(type.label, focused ? white : current ? aqua :
																				text_1,
						left + 14.f, baseline(type.label, top + 15.f), label);
					if (current)
					{
						constexpr std::u32string_view note = U"Selected";
						dropdown_layer.text(type.body, focused ? rgb(0xFFFFFF, .75f) : text_3, left + width - 14.f - text_width(type.body, note),
							baseline(type.body, top + 15.f), note);
					}
				}
			}

			void foot()
			{
				// Help line for the focused row, with a faint underline as wide as the text.
				help_line(chrome, atlas, type, view.help, view.controls);
				// Control bar: only the buttons the menu acts on in its current state, then the clip keys at its right end.
				const f32 limit = clip_legend(chrome, atlas, type, clips);
				prompt_bar(chrome, atlas, type.caption, control_bar::left, control_bar::centre, limit, view.prompts);
			}

			// An online set's own rows in the set panels' voice: the fight stays in view under the held frame, the room's kind as a
			// gold tag over the MENU headline on this player's side, the rows as the game's name plates with the focused one
			// gold, Input Delay's value between < and > (a padlock and no arrows when the set locks it), the controls at the
			// foot and the connection line under the fight.
			void online_top()
			{
				namespace at = pbd::set_notices::layout;
				const bool right = view.side == 1;
				const auto side = right ? notices::align::right : notices::align::left;
				const auto edge = [right](f32 x)
				{
					return at::picture().from_side(right, x);
				};
				notices::held_frame(out, .28f, right ? 1 : 0);
				const auto set = pbd::set_notices::load();
				const bool current_set = set.active && set.generation == static_cast<u64>(Emu.GetEmulationIdentifier());
				const std::string_view tag = !current_set                                   ? "Online" :
				                             set.mode == pbd::set_notices::set_mode::ranked ? "Ranked" :
				                             set.mode == pbd::set_notices::set_mode::quick  ? "Quick Match" :
				                                                                              "Lobby";
				const auto& f = notices::type();
				const auto tag_words = utf8_to_u32string(pbd::set_notices::upper(tag));
				const f32 tag_y = at::between_headline_y - 34.f;
				notices::tracked(&out, f.row, rgb(0x000000, .8f), edge(at::menu_x + 2.f) + 1.f, tag_y + 1.f, tag_words, 1.f, .24f, side);
				notices::tracked(&out, f.row, gold, edge(at::menu_x + 2.f), tag_y, tag_words, 1.f, .24f, side);
				notices::chrome(&out, edge(at::menu_x), at::between_headline_y, "MENU", at::headline_em, false, side);
				const u32 count = static_cast<u32>(view.entries.size());
				const u32 focus = count ? std::min(view.top_focus, count - 1) : 0;
				for (u32 i = 0; i < count; ++i)
				{
					const bool delay = i == 0 && view.delay_row;
					notices::row_view row;
					row.label = view.entries[i];
					row.enabled = !(delay && view.delay_locked) && (!view.leaving || i == focus);
					row.focus = i == focus;
					const auto box = menu::online_entry_rect(i, right);
					notices::plate_row(out, atlas, row, box.x, box.y, box.w, side, view.side, i + 1 == count);
					if (delay)
						plate_delay(box.x, box.y, row.focus && row.enabled);
				}
				notices::prompts(out, atlas, view.prompts, right);
				if (!connection.text.empty())
					notices::net_line(&out, connection.bars, connection.text, 640.f, at::net_y, notices::align::centre, type.body);
			}

			// Input Delay's value at the far end of its plate, toward the screen's middle.
			void plate_delay(f32 x, f32 top, bool focused)
			{
				namespace at = pbd::set_notices::layout;
				const color4f ink = focused ? notices::chosen_ink : view.delay_locked ? rgb(0xE9EEED, .38f) :
				                                                                        notices::row_ink;
				const f32 centre_x = menu::delay_centre(x, view.side);
				const f32 centre_y = top + at::row_label_y;
				const auto value = utf8_to_u32string(std::to_string(view.delay_value));
				const f32 width = text_width(type.label, value);
				out.text(type.label, ink, std::round(centre_x - width / 2.f), baseline(type.label, centre_y), value);
				if (view.delay_locked)
				{
					const f32 lx = centre_x - width / 2.f - 22.f, body = centre_y - 2.f;
					out.rect(layer::b_lines, ink, lx, body, 12.f, 9.f);
					out.rect(layer::b_lines, ink, lx + 2.f, body - 6.f, 2.f, 6.f);
					out.rect(layer::b_lines, ink, lx + 8.f, body - 6.f, 2.f, 6.f);
					out.rect(layer::b_lines, ink, lx + 2.f, body - 8.f, 8.f, 2.f);
					return;
				}
				out.sprite(atlas, pbd::glyphs::chevron_l, centre_x - 34.f, centre_y - 6.f);
				out.sprite(atlas, pbd::glyphs::chevron_r, centre_x + 27.f, centre_y - 6.f);
			}

			void draw(compiled_resource& compiled)
			{
				if (view.top && view.online)
				{
					online_top();
					compiled.clear();
					out.flush(compiled);
					return;
				}
				dropdown_layer.fit_across(pbd::overlay_canvas::menu_line);
				chrome.fit_across(pbd::overlay_canvas::foot_line);
				background();
				if (view.top)
					top_rows();
				else if (view.controls)
				{
					controls_help();
					controls_rows();
				}
				else
				{
					timing_legend();
					settings_rows();
				}
				if (view.dropdown)
					dropdown();
				foot();
				compiled.clear();
				out.flush(compiled);
				dropdown_layer.flush(compiled);
				chrome.flush(compiled);
			}
		};

		void pbd_settings_overlay::refresh(const pbd::settings_menu::view& view)
		{
			assets::get();
			static const fonts type = preload_fonts();
			// An online set's own rows are laid out in the picture; every other page spans the canvas.
			const f32 scale = view.top && view.online ? m_output_scale : m_output_scale * fitted_scale();
			settings_drawing draw{view, type, atlas_ref::pick(scale, pbd_xbox_glyphs()), scale, m_legend, m_connection};
			draw.draw(m_compiled);
		}
	} // namespace overlays
} // namespace rsx
