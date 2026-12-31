#include "stdafx.h"
#include "pbd_overlays.h"
#include "pbd_overlay_drawing.h"
#include "pbd_notice_drawing.h"
#include "pbd_score_strip_drawing.h"
#include "Emu/PBD/core/match/pbd_spectator_mouse.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

// A watcher's screen over the watched game, and the corner chat.

namespace rsx
{
	namespace overlays
	{
		using namespace pbd_ui;
		namespace ui = pbd::spectator_ui;
		namespace pointer = pbd::spectator::mouse;

		// A chat message as it is drawn: its author in gold and the text after it, wrapped to two lines.
		struct chat_message
		{
			static constexpr f32 pitch = 22.f;
			std::u32string author; // empty: the text stands alone
			std::array<std::u32string, 2> lines{};
			usz count = 0;

			void wrap(const fonts& type, std::string_view name, std::string_view text, f32 width)
			{
				if (!name.empty())
					author = utf8_to_u32string(name);
				const f32 name_w = author.empty() ? 0.f : text_width(type.caption, author) + 8.f;
				count = std::max<usz>(1, wrap_text(type.body, utf8_to_u32string(text), width - name_w, width, lines.data(), lines.size()));
			}
			// `centre`: the first line's centre, moved under the message.
			void draw(layer& out, const fonts& type, f32 left, f32& centre, color4f ink, f32 opacity = 1.f) const
			{
				f32 x = left;
				if (!author.empty())
					x += out.text(type.caption, faded(gold, opacity), x, baseline(type.caption, centre), author) + 8.f;
				for (usz i = 0; i < count; ++i)
				{
					out.text(type.body, faded(ink, opacity), i ? left : x, baseline(type.body, centre), lines[i]);
					centre += pitch;
				}
			}
		};

		void pbd_corner_chat_overlay::init()
		{
			pbd_ui::preload_fonts();
			pbd_ui::assets::get();
			m_compiled.clear();
			visible = false;
		}

		void pbd_corner_chat_overlay::update(u64)
		{
			m_snapshot = pbd::corner_chat::load();
			visible = !Emu.IsStopped() && m_snapshot.generation == static_cast<u64>(Emu.GetEmulationIdentifier()) && m_snapshot.count;
			m_compiled.clear();
			if (!visible)
				return;
			static const fonts type = preload_fonts();
			// Bottom-left panel (the feedback panel's translucent fill, no box), newest message at the bottom. A message fades as
			// a whole and the panel follows the newest one.
			constexpr f32 left = 34.f, width = 420.f, pad = 12.f;
			// The narrower 4:3 picture leaves no room beside the centred connection line, so the panel stands above its row.
			const f32 bottom = pbd::display_shape::requested() == pbd::display_shape::shape::wide ? 696.f : 666.f;
			std::array<chat_message, pbd::corner_chat::max_lines> messages{};
			const usz count = std::min<usz>(m_snapshot.count, messages.size());
			usz total = 0;
			f32 panel_alpha = 0.f;
			for (usz i = 0; i < count; ++i)
			{
				const auto& line = m_snapshot.lines[i];
				messages[i].wrap(type, line.author, line.author.empty() ? line.text : line.body, width - 2.f * pad);
				total += messages[i].count;
				panel_alpha = std::max(panel_alpha, line.opacity);
			}
			const f32 top = bottom - (2.f * 8.f + chat_message::pitch * total);
			layer out;
			out.fit_across(pbd::overlay_canvas::foot_line);
			out.image(layer::b_under, &assets::get().panel, rgb(0xFFFFFF, .62f * panel_alpha), left, top, left + width, bottom);
			out.rect(layer::b_lines, faded(top_edge, panel_alpha), left, top, width, 1.f);
			out.rect(layer::b_lines, faded(edge_dark, panel_alpha), left, bottom - 2.f, width, 2.f);
			f32 centre = top + 8.f + chat_message::pitch / 2.f;
			for (usz i = 0; i < count; ++i)
				messages[i].draw(out, type, left + pad, centre, text_1, m_snapshot.lines[i].opacity);
			out.flush(m_compiled);
		}

		compiled_resource pbd_corner_chat_overlay::get_compiled()
		{
			if (!visible || Emu.IsStopped() || m_snapshot.generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
				return {};
			return pbd::corner_chat::compile_if_current(m_snapshot, [&]()
				{
					return m_compiled;
				});
		}

		// A control-bar group as a click target: the bar's 32-unit line around its centre.
		static void clickable(pointer::layout& targets, const layer& drawn, f32 x, f32 centre, f32 width, std::string_view keys)
		{
			if (const u16 bit = ui::prompt_button(keys))
				targets.add(drawn.placed().area(
					pointer::target{x, centre - 16.f, width, 32.f, bit == pbd::pad_bits::up ? pointer::kind::view : pointer::kind::button, bit}));
		}

		struct watcher_screen_drawing
		{
			layer& out;
			const fonts& type;
			const atlas_ref& atlas;
			const ui::view& screen;
			u64 now_ms;
			pointer::layout& targets;
			const ui::screen_parts& parts;
			static constexpr f32 chat_left = 40.f, chat_top = 196.f, chat_width = 480.f, chat_height = 412.f, chat_pad = 14.f, chat_inner = chat_width - 2.f * chat_pad;

			void bar()
			{
				// The bar on the bottom scrim: glyphs and a label per group from the left, with a gold unread count beside Chat.
				// The names and the set score are the strip's, at the top.
				if (parts.bar && screen.bar)
				{
					bar_scrim(out);
					const auto items = ui::bar_items(screen);
					prompt_bar(out, atlas, type.caption, control_bar::left, control_bar::centre, control_bar::right, items, [&](usz i, f32 at, f32 width)
						{
							clickable(targets, out, at, control_bar::centre, width, items[i].keys);
						});
				}
			}

			void preview()
			{
				// A new chat line while the chat is closed: author in aqua, the text on one line, fading out after a few seconds.
				if (parts.preview && screen.new_line)
				{
					const f32 alpha = ui::preview_opacity(screen.new_line_since_ms, now_ms);
					if (alpha > 0.f)
					{
						constexpr f32 x = 40.f, top = 610.f, w = 560.f, h = 42.f, centre = top + h / 2.f;
						out.image(layer::b_under, &assets::get().panel, rgb(0xFFFFFF, .9f * alpha), x, top, x + w, top + h);
						out.rect(layer::b_lines, faded(aqua, alpha), x + 14.f, top + 9.f, 3.f, h - 18.f);
						f32 cursor = x + 27.f;
						if (!screen.new_line->author.empty())
							cursor += out.text(type.label, faded(aqua, alpha), cursor, baseline(type.label, centre), utf8_to_u32string(screen.new_line->author)) + 10.f;
						out.text(type.body, faded(text_1, alpha), cursor, baseline(type.body, centre),
							fit_text(type.body, utf8_to_u32string(screen.new_line->text), std::max(0.f, x + w - 16.f - cursor)));
					}
				}
			}

			void chat_tabs()
			{
				const auto& chat = *screen.chat;
				dialog_frame(out, chat_left, chat_top, chat_width, chat_height);
				const f32 tab_centre = chat_top + 19.f;
				f32 tab_x = chat_left + chat_pad;
				if (chat.tabs.size() > 1)
				{
					const f32 glyph = rich_text(&out, atlas, {type.caption, white, 16.f}, tab_x, tab_centre, "{l1}");
					clickable(targets, out, tab_x, tab_centre, glyph, "{l1}");
					tab_x += glyph + 12.f;
				}
				for (usz i = 0; i < chat.tabs.size(); ++i)
				{
					const bool current = i == chat.tab;
					const f32 tab_w = out.text(type.label, current ? text_1 : text_3, tab_x, baseline(type.label, tab_centre), utf8_to_u32string(chat.tabs[i]));
					if (current)
						out.rect(layer::b_lines, crimson, tab_x, chat_top + 34.f, tab_w, 2.f);
					else
						targets.add(out.placed().area(pointer::target{tab_x - 6.f, chat_top + 2.f, tab_w + 12.f, 34.f, pointer::kind::tab, static_cast<u32>(i)}));
					tab_x += tab_w + 22.f;
				}
				if (chat.tabs.size() > 1)
				{
					const f32 glyph = rich_text(&out, atlas, {type.caption, white, 16.f}, tab_x - 10.f, tab_centre, "{r1}");
					clickable(targets, out, tab_x - 10.f, tab_centre, glyph, "{r1}");
				}
				out.rect(layer::b_lines, top_edge, chat_left, chat_top + 38.f, chat_width, 1.f);
			}

			void chat_log()
			{
				const auto& chat = *screen.chat;
				// A lobby line stands in the dim ink without an author. As many of the newest lines as fit, the newest at the bottom.
				constexpr f32 pitch = chat_message::pitch;
				const f32 log_top = chat_top + 46.f, log_bottom = chat_top + chat_height - 64.f;
				std::vector<std::pair<chat_message, color4f>> entries;
				usz rows = 0;
				const usz max_rows = static_cast<usz>((log_bottom - log_top) / pitch);
				for (usz i = chat.lines.size(); i-- > 0;)
				{
					const auto& line = chat.lines[i];
					chat_message message;
					message.wrap(type, line.system ? std::string_view{} : line.author, line.text, chat_inner);
					if (rows + message.count > max_rows)
						break;
					rows += message.count;
					entries.emplace_back(std::move(message), line.system ? text_3 : text_1);
				}
				f32 centre = log_bottom - pitch * static_cast<f32>(rows) + pitch / 2.f;
				for (usz i = entries.size(); i-- > 0;)
					entries[i].first.draw(out, type, chat_left + chat_pad, centre, entries[i].second);
				out.rect(layer::b_lines, top_edge, chat_left + chat_pad, chat_top + chat_height - 60.f, chat_inner, 1.f);
				if (!chat.to.empty())
					out.text(type.caption, text_2, chat_left + chat_pad, baseline(type.caption, chat_top + chat_height - 46.f), fit_text(type.caption, utf8_to_u32string(chat.to), chat_inner));
			}

			void draw()
			{
				out.fit_across(pbd::overlay_canvas::foot_line);
				bar();
				preview();
				if (parts.chat)
				{
					chat_tabs();
					chat_log();
				}
			}
		};

		// The launcher's notice on the watch (how far behind live it runs, that it is skipping there): a top-centre band like
		// a replay's fast-forward band, in every view, fading out as the chat preview does.
		static void draw_notice(layer& out, const fonts& type, const ui::turn_notice& notice, f32 alpha)
		{
			if (alpha <= 0.f)
				return;
			out.fit_across(pbd::overlay_canvas::watch_line);
			message_band(out, type.caption, fit_text(type.caption, utf8_to_u32string(notice.text), 900.f), alpha);
		}

		// The watcher's own turn in the lobby: YOUR TURN in the notices' gold chrome headline with the launcher's line under it, on
		// a top-centre band with a gold rule along its foot. The band sits under the game's life bars, timer and round lamps (they
		// end near y 113) and the score strip, and above the round calls and the K.O. in the middle of the picture, so it reads in
		// every phase; over the cover it sits above the cover's words and its prompt bar. The preview and the button bar keep the
		// foot, and a clip toast drops under the band (clips::hud::turn_drop, which follows `bottom`). Every number of its look is
		// here.
		struct turn_look
		{
			static constexpr std::string_view title = "YOUR TURN";
			static constexpr f32 centre_x = 640.f, top = 118.f, bottom = 188.f;
			static constexpr f32 title_y = 143.f, title_em = 30.f;
			// The line in the notices' Barlow under the headline, cut with an ellipsis past line_room, with the soft shadow
			// notices::line gives it (drawn here, since that helper does not cut the line).
			static constexpr f32 line_y = 172.f, line_room = 600.f;
			static constexpr f32 shadow_x = 1.f, shadow_y = 1.5f, shadow_alpha = .8f;
			// The gold rule along the foot.
			static constexpr f32 rule_h = 2.f, rule_alpha = .85f;
		};

		static void draw_turn(layer& out, const ui::turn_notice& turn)
		{
			using look = turn_look;
			out.fit_across(pbd::overlay_canvas::turn_line);
			font* face = pbd_ui::notices::type().line;
			const auto line = face ? fit_text(face, utf8_to_u32string(turn.text), look::line_room) : std::u32string{};
			const f32 line_w = face ? text_width(face, line) : 0.f;
			const f32 content = std::max(pbd_ui::notices::chrome(nullptr, 0.f, 0.f, look::title, look::title_em, true), line_w);
			if (content <= 0.f)
				return;
			const auto at = centred_band(content);
			band_frame(out, at, look::top, look::bottom);
			band_strip(out, layer::b_lines, faded(gold, look::rule_alpha), at.left, at.right, look::bottom - look::rule_h, look::bottom);
			pbd_ui::notices::chrome(&out, look::centre_x, look::title_y, look::title, look::title_em, true, pbd_ui::notices::align::centre);
			if (line.empty())
				return;
			const f32 x = std::round(look::centre_x - line_w / 2.f), base = baseline(face, look::line_y);
			out.text(face, rgb(0x000000, look::shadow_alpha), x + look::shadow_x, base + look::shadow_y, line);
			out.text(face, text_1, x, base, line);
		}

		void pbd_spectator_overlay::init()
		{
			pbd_ui::preload_fonts();
			pbd_ui::assets::get();
			pbd_ui::score_strip::preload();
			m_compiled.clear();
			visible = true;
			update(0);
		}

		static void draw_watch_preparation(layer& out, const fonts& type, const pbd::spectator::presentation& display, bool offer_skip,
			f32 output_scale, pointer::layout& targets)
		{
			const auto centred = [&](font* f, color4f ink, f32 centre_y, std::string_view text)
			{
				const auto wide = utf8_to_u32string(text);
				out.text(f, ink, std::round(640.f - text_width(f, wide) / 2.f), baseline(f, centre_y), wide);
			};
			// Preparation hides the game completely: the panel gradient across the screen with the state centred on it.
			out.natural();
			out.image(layer::b_under, &assets::get().panel, white, 0.f, 0.f, overlay::virtual_width, overlay::virtual_height);
			out.fit_across(pbd::overlay_canvas::menu_line);
			centred(type.caption, text_3, 326.f, "PROJECT BACKDASH");
			// Between a drawn game and its replay.
			if (!display.notice.empty())
			{
				centred(type.title, text_1, 352.f, "DRAW");
				centred(type.body, text_2, 384.f, display.notice);
			}
			// Between two games of the set (the launcher's waiting control): what the watch waits for.
			else if (!display.waiting_title.empty())
			{
				centred(type.title, text_1, 352.f, display.waiting_title);
				centred(type.body, text_2, 384.f, display.waiting_text);
			}
			else
			{
				centred(type.title, text_1, 352.f, display.catch_up ? "CATCHING UP" : "PREPARING TO WATCH");
				centred(type.body, text_2, 384.f, display.catch_up ? "Catching up with the live match." : "The match appears here in a moment.");
			}
			if (display.mode != pbd::spectator::view_mode::broadcast)
			{
				out.fit_across(pbd::overlay_canvas::foot_line);
				const auto atlas = atlas_ref::pick(output_scale * fitted_scale(), pbd_xbox_glyphs());
				// Circle still ends a chat that was open when the cover came.
				const std::array<prompt_item, 2> items{{{"{circle}", targets.chat ? "End Chat" : "Stop Watching"}, {"{start}", "Skip to Live"}}};
				prompt_bar(out, atlas, type.caption, control_bar::left, control_bar::centre, control_bar::right,
					std::span<const prompt_item>(items.data(), display.catch_up && offer_skip ? 2 : 1),
					[&](usz i, f32 at, f32 width)
					{
						clickable(targets, out, at, control_bar::centre, width, items[i].keys);
					});
			}
		}

		// Whether the analysis history draws: the game shows and has played at least one frame.
		static bool analyzing(const pbd::spectator::presentation& display)
		{
			return !display.hidden && display.mode == pbd::spectator::view_mode::analyze && display.native_through != 0;
		}

		static void draw_watcher_status(layer& out, const fonts& type, const pbd::spectator::presentation& display)
		{
			out.fit_across(pbd::overlay_canvas::watch_line);
			// Watcher status: a top-centre band under the stock HUD. The mode, the players with the set score between them,
			// then how far behind live the view runs (or the analyzed game, frame and sync state), separated by thin rules.
			const std::string dot = "  \xC2\xB7  ";
			struct run
			{
				std::u32string text;
				font* f = nullptr;
				color4f ink;
			};
			std::array<run, 3> runs{};
			usz count = 0;
			runs[count++] = {utf8_to_u32string(display.mode == pbd::spectator::view_mode::analyze ? "Analyze" : "Watching"), type.caption, text_3};
			if (display.left_name.empty() && display.right_name.empty())
				runs[count++] = {U"Waiting for the next set", type.caption, text_1};
			else
				runs[count++] = {utf8_to_u32string(display.left_name + "   " + std::to_string(display.left_score) + " \xE2\x80\x93 " +
												   std::to_string(display.right_score) + "   " + display.right_name),
					type.caption, text_1};
			if (display.mode == pbd::spectator::view_mode::analyze)
			{
				const char* sync = display.sync_mask == 7 ? "Combat sync verified" : display.sync_mask ? "Selected sync verified" :
				                                                                                         "Menu inputs verified";
				runs[count++] = {utf8_to_u32string("Game " + std::to_string(display.native_game) + dot + "Frame " + std::to_string(display.native_through) + dot + sync),
					type.body, text_2};
			}
			else if (display.mode != pbd::spectator::view_mode::broadcast)
				runs[count++] = {utf8_to_u32string("About " + std::to_string((display.delay_frames + 30) / 60) + " s behind"), type.body, text_2};
			constexpr f32 gap = 10.f, centre = 109.f;
			f32 content = 0.f;
			for (usz i = 0; i < count; ++i)
				content += text_width(runs[i].f, runs[i].text) + (i ? 2.f * gap + 1.f : 0.f);
			const auto at = centred_band(content);
			band_frame(out, at, 92.f, 126.f);
			f32 x = at.text();
			for (usz i = 0; i < count; ++i)
			{
				if (i)
				{
					out.rect(layer::b_lines, separator, x + gap, centre - 8.f, 1.f, 16.f);
					x += 2.f * gap + 1.f;
				}
				x += out.text(runs[i].f, runs[i].ink, x, baseline(runs[i].f, centre), runs[i].text);
			}
		}

		static void draw_analysis_history(layer& out, const atlas_ref& atlas, const pbd::spectator::presentation& display)
		{
			out.fit_across(pbd::overlay_canvas::history_line);
			// Both pads' executed history in the Practice columns, newest on top, the attack buttons as the watcher's own
			// controller shows them. A count in gold marks a run whose applied word differs from the recorded one.
			const auto faces = face_diamond_for(pbd::controllers::read_display());
			for (u32 port = 0; port < 2; ++port)
			{
				const u32 runs_held = std::min<u32>(display.history_count[port], pbd::spectator::presentation::history_runs);
				history_column(out, atlas, port, runs_held, [&](u32 i)
					{
						const auto& held = display.history[port][runs_held - 1 - i];
						return history_row{held.applied, held.frames, held.held != held.applied ? gold : white};
					},
					faces);
			}
		}

		void pbd_spectator_overlay::update(u64)
		{
			pointer::layout targets;
			compose(targets);
			pointer::publish(targets);
		}

		void pbd_spectator_overlay::compose(pointer::layout& targets)
		{
			if (Emu.IsStopped())
			{
				visible = false;
				return;
			}
			const auto display = pbd::spectator::load_presentation(static_cast<u64>(Emu.GetEmulationIdentifier()));
			visible = display.active;
			m_compiled.clear();
			if (!visible)
				return;
			m_cover = display.hidden;
			m_analyze = analyzing(display);
			static const fonts type = preload_fonts();
			// The revisions are read before their values, so a screen or a view published meanwhile is drawn by the next update
			// (get_compiled checks both). The watcher's turn in the lobby shows over the cover as over the game (turn_shown).
			m_screen_revision = pbd::spectator_ui::revision();
			m_view_revision = pbd::watch_view::revision();
			const auto screen = pbd::spectator_ui::load(static_cast<u64>(Emu.GetEmulationIdentifier()));
			targets.chat = screen.chat.has_value();
			layer out;
			if (m_cover)
			{
				// The turn's line asks for Start, so the cover offers no Skip to Live while it shows.
				draw_watch_preparation(out, type, display, !screen.turn, m_output_scale, targets);
				if (screen.turn)
					draw_turn(out, *screen.turn);
				out.flush(m_compiled);
				return;
			}

			// A launcher that sends the watcher's own screen (watch_ui) gets the spectator HUD instead of the status band,
			// and only while a fight is on screen: nothing in the intros, at a K.O. or between rounds. The tournament score strip
			// over the life bars has its own rule (strip_shown): it stays in a broadcast and between fights. The view the player
			// chose (pbd_watch_view.h), read once here, says which groups draw.
			const auto parts = ui::parts(screen, pbd::watch_view::current(), m_analyze, display.mode == pbd::spectator::view_mode::broadcast);
			const u64 now_ms = pbd::steady_ms();
			if (parts.strip)
			{
				out.fit_across(pbd::overlay_canvas::head_line);
				pbd_ui::score_strip::draw(out, ui::strip_of(screen));
			}
			if (parts.status)
				draw_watcher_status(out, type, display);
			if (parts.notice)
				draw_notice(out, type, *screen.notice, ui::preview_opacity(screen.notice_since_ms, now_ms));
			if (parts.turn)
				draw_turn(out, *screen.turn);
			if (parts.bar || parts.preview || parts.chat)
			{
				const auto atlas = atlas_ref::pick(m_output_scale * fitted_scale(), pbd_xbox_glyphs());
				watcher_screen_drawing draw{out, type, atlas, screen, now_ms, targets, parts};
				draw.draw();
			}
			if (parts.history)
				draw_analysis_history(out, atlas_ref::pick(m_output_scale * fitted_scale(), pbd_xbox_glyphs()), display);
			targets.picture = parts.picture;
			out.flush(m_compiled);
		}

		compiled_resource pbd_spectator_overlay::get_compiled()
		{
			if (Emu.IsStopped())
				return {};
			// A newly requested hide cannot compose a stale exposed frame between update and compilation.
			const auto display = pbd::spectator::load_presentation(static_cast<u64>(Emu.GetEmulationIdentifier()));
			const bool picture_changed = display.active != visible || display.hidden != m_cover || analyzing(display) != m_analyze;
			if (picture_changed || m_screen_revision != pbd::spectator_ui::revision() || m_view_revision != pbd::watch_view::revision())
				update(0);
			return m_compiled;
		}
	} // namespace overlays
} // namespace rsx
