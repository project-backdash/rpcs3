#include "stdafx.h"
#include "pbd_overlays.h"
#include "pbd_overlay_drawing.h"
#include "pbd_notice_drawing.h"
#include "pbd_costume_drawing.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/display/pbd_watch_view.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_presentation.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

// The notices over a lobby set's own screens: the waits, the fade to black at the hand-off, the select countdown, the VS
// cards and the search line.

namespace rsx
{
	namespace overlays
	{
		void pbd_wait_overlay::init()
		{
			pbd_ui::preload_fonts();
			pbd_ui::notices::type();
			pbd_ui::assets::get();
			m_compiled.clear();
			visible = false;
		}

		// The black the picture fades to once the lobby has ended the set, over everything the set drew (this overlay comes
		// after the launcher's panel), 0..1.
		static f32 pbd_handoff_shade()
		{
			return pbd::set_notices::handoff_shade(static_cast<u64>(Emu.GetEmulationIdentifier()), pbd::steady_ms());
		}

		static void dim(pbd_ui::layer& out, f32 strength)
		{
			out.shade(pbd_ui::layer::b_under, pbd_ui::rgb(0x050203, strength));
		}

		static void draw_controller_wanted(pbd_ui::layer& out)
		{
			using namespace pbd_ui;
			namespace at = pbd::set_notices::layout;
			notices::chrome(&out, 640.f, at::controller_headline_y, pbd::session_wait::controller_title, at::wait_em, false, notices::align::centre);
			notices::line(out, 640.f, at::controller_line_y, pbd::session_wait::controller_line, notices::align::centre, text_2);
		}

		// The gold line fills toward the moment Leave opens, the waited time at caption size beside it.
		static void draw_waited(pbd_ui::layer& out, u32 seconds, f32 line_y)
		{
			using namespace pbd_ui;
			namespace at = pbd::set_notices::layout;
			const auto clock = utf8_to_u32string(pbd::session_wait::elapsed(seconds));
			const auto& f = notices::type();
			const f32 clock_w = notices::tracked(nullptr, f.caption, text_2, 0.f, line_y, clock, 1.f, .12f);
			const f32 left = std::round(640.f - (at::wait_track_w + 12.f + clock_w) / 2.f);
			const f32 share = std::min(1.f, static_cast<f32>(seconds) / static_cast<f32>(pbd::session_wait::opens_after().load(std::memory_order_acquire)));
			out.rect(layer::b_lines, rgb(0xE9EEED, .18f), left, line_y - 1.f, at::wait_track_w, 2.f);
			out.rect(layer::b_lines, gold, left, line_y - 1.f, at::wait_track_w * share, 2.f);
			notices::tracked(&out, f.caption, rgb(0x000000, .8f), left + at::wait_track_w + 13.f, line_y + 1.f, clock, 1.f, .12f);
			notices::tracked(&out, f.caption, text_2, left + at::wait_track_w + 12.f, line_y, clock, 1.f, .12f);
		}

		// The way out, centred above the connection line, with the two-second hold filling under it.
		static void draw_leave_prompt(pbd_ui::layer& out, const pbd_ui::atlas_ref& atlas, std::string_view words)
		{
			using namespace pbd_ui;
			namespace at = pbd::set_notices::layout;
			const auto& f = notices::type();
			const rich_style style{f.line, text_1, 16.f};
			if (!style.f)
				return;
			const f32 width = rich_text(nullptr, atlas, style, 0.f, at::wait_prompt_y, words);
			const f32 x = std::round(640.f - width / 2.f);
			rich_style shadow{style.f, rgb(0x000000, .8f), 16.f};
			shadow.glyph_tint = rgb(0x000000, .6f);
			rich_text(&out, atlas, shadow, x + 1.f, at::wait_prompt_y + 1.5f, words);
			rich_text(&out, atlas, style, x, at::wait_prompt_y, words);
			const f32 held = std::min(1.f, static_cast<f32>(pbd::session_wait::leave_held_ms().load(std::memory_order_acquire)) /
											   static_cast<f32>(pbd::session_wait::leave_hold.count()));
			if (held > 0.f)
			{
				out.rect(layer::b_lines, rgb(0xE9EEED, .18f), x, at::wait_prompt_y + 13.f, width, 2.f);
				out.rect(layer::b_lines, crimson, x, at::wait_prompt_y + 13.f, width * held, 2.f);
			}
		}

		static void draw_wait(pbd_ui::layer& out, const pbd_ui::atlas_ref& atlas, bool reconnecting)
		{
			using namespace pbd_ui;
			namespace at = pbd::set_notices::layout;
			// The other player's name as the set names it, else the launcher's.
			const auto set = pbd::set_notices::load();
			const bool named = set.active && set.generation == static_cast<u64>(Emu.GetEmulationIdentifier());
			const std::string name = named ? set.sides[set.local ^ 1].name : pbd::session_wait::peer_name();
			const u32 waited = pbd::session_wait::seconds().load(std::memory_order_acquire);
			notices::chrome(&out, 640.f, reconnecting ? at::reconnect_headline_y : at::wait_headline_y, pbd::session_wait::title(name, reconnecting),
				at::wait_em, false, notices::align::centre);
			draw_waited(out, waited, reconnecting ? at::reconnect_line_y : at::wait_line_y);
			const auto leave = pbd::session_wait::leave().load(std::memory_order_acquire);
			if (pbd::session_wait::leave_open(waited, leave, pbd::session_wait::opens_after().load(std::memory_order_acquire)))
				draw_leave_prompt(out, atlas, pbd::session_wait::leave_prompt(leave));
		}

		void pbd_wait_overlay::update(u64)
		{
			using namespace pbd_ui;
			const bool waiting = pbd::session_wait::showing().load(std::memory_order_acquire);
			const bool controller = pbd::session_wait::controller_wanted().load(std::memory_order_acquire);
			const f32 handoff = Emu.IsStopped() ? 0.f : pbd_handoff_shade();
			visible = !Emu.IsStopped() && (waiting || controller || handoff > 0.f);
			m_compiled.clear();
			if (!visible)
				return;
			layer out;
			if (handoff > 0.f)
			{
				out.shade(layer::b_under, rgb(0x000000, handoff));
				out.flush(m_compiled);
				return;
			}
			// No box: the headline sits on the loading cover when it is up (the cover gives it the middle), and over the held game,
			// dimmed, otherwise.
			const auto panel = pbd::game_overlay::load();
			const bool reconnecting = waiting && pbd::session_wait::recovering().load(std::memory_order_acquire);
			if (reconnecting)
				dim(out, .5f);
			else if (!panel.visible || !panel.selection_transition)
				dim(out, .55f);
			if (waiting)
				draw_wait(out, atlas_ref::pick(m_output_scale, pbd_xbox_glyphs()), reconnecting);
			else
				draw_controller_wanted(out);
			out.flush(m_compiled);
		}

		compiled_resource pbd_wait_overlay::get_compiled()
		{
			// The session clears the flags the moment both PCs go on; a frame compiled before that never shows after it.
			if (!visible || Emu.IsStopped() ||
				!(pbd::session_wait::showing().load(std::memory_order_acquire) || pbd::session_wait::controller_wanted().load(std::memory_order_acquire) ||
					pbd_handoff_shade() > 0.f))
				return {};
			return m_compiled;
		}

		void pbd_select_band_overlay::init()
		{
			pbd_ui::preload_fonts();
			pbd_ui::assets::get();
			pbd_ui::costume::prepare();
			m_compiled.clear();
			m_revision = ~u64{0};
			visible = false;
		}

		void pbd_select_band_overlay::update(u64)
		{
			if (Emu.IsStopped())
			{
				visible = false;
				m_compiled.clear();
				return;
			}
			// The session publishes a new band only when a drawn value changed, so the draw list is rebuilt at most once a boundary.
			const u64 revision = pbd::select_band::revision();
			const u64 costume_revision = pbd::costume_panel::revision();
			const u64 text_revision = font::text_revision();
			const u64 prompt_revision = pbd::controllers::display_revision();
			const u64 picture_revision = pbd::notice_art::revision();
			if (revision == m_revision && costume_revision == m_costume_revision && text_revision == m_text_revision &&
				prompt_revision == m_prompt_revision && picture_revision == m_picture_revision && m_compiled_scale == m_output_scale)
				return;
			m_revision = revision;
			m_costume_revision = costume_revision;
			m_prompt_revision = prompt_revision;
			m_picture_revision = picture_revision;
			m_text_revision = text_revision;
			refresh(pbd::select_band::load());
		}

		// Whole seconds as a countdown shows them: two digits ("07").
		static std::u32string two_digits(u32 value)
		{
			const u32 shown = std::min<u32>(value, 99);
			return {static_cast<char32_t>(U'0' + shown / 10), static_cast<char32_t>(U'0' + shown % 10)};
		}

		// The countdown band, top centre (y 52..92): the title, the seconds in the display face between thin
		// rules and an optional detail (in the secondary ink while the other player is still choosing), over a crimson bar along the
		// band's bottom edge that drains with `share` (the part of the countdown left).
		static void countdown_band(pbd_ui::layer& out, const pbd_ui::fonts& type, std::u32string_view title, std::u32string_view seconds, std::u32string_view detail,
			bool detail_waiting, f32 share)
		{
			using namespace pbd_ui;
			constexpr f32 gap = 12.f, timer_box = 48.f, top = 52.f, bottom = 92.f, centre = (top + bottom) / 2.f;
			const f32 content = text_width(type.label, title) + gap + 1.f + gap + timer_box +
			                    (detail.empty() ? 0.f : gap + 1.f + gap + text_width(type.caption, detail));
			const auto at = centred_band(content);
			band_frame(out, at, top, bottom);
			f32 x = at.text();
			x += out.text(type.label, text_1, x, baseline(type.label, centre), title) + gap;
			out.rect(layer::b_lines, separator, x, centre - 9.f, 1.f, 18.f);
			x += 1.f + gap;
			out.text(type.timer, text_1, x + (timer_box - text_width(type.timer, seconds)) / 2.f, baseline(type.timer, centre), seconds);
			x += timer_box;
			if (!detail.empty())
			{
				x += gap;
				out.rect(layer::b_lines, separator, x, centre - 9.f, 1.f, 18.f);
				x += 1.f + gap;
				out.text(type.caption, detail_waiting ? text_2 : text_1, x, baseline(type.caption, centre), detail);
			}
			out.rect(layer::b_lines, rgb(0xE9EEED, .16f), at.text(), bottom - 2.f, content, 2.f);
			out.rect(layer::b_lines, crimson, at.text(), bottom - 2.f, content * std::clamp(share, 0.f, 1.f), 2.f);
		}

		void pbd_select_band_overlay::refresh(const pbd::select_band::snapshot& band)
		{
			using namespace pbd_ui;
			m_compiled.clear();
			m_compiled_scale = m_output_scale;
			auto costume = pbd::costume_panel::load();
			const u64 generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			costume.visible = costume.visible && costume.generation == generation;
			const bool band_visible = band.visible && band.generation == generation;
			visible = band_visible || costume.visible;
			if (!visible)
				return;
			static const fonts type = preload_fonts();
			const auto atlas = atlas_ref::pick(m_output_scale * fitted_scale(), pbd_xbox_glyphs());
			// The select countdown over the stock select (the shared countdown band), and for the stage picker a lighter
			// second band under it with the stage select's controls. No game art: the stock select stays visible around it.
			layer out;
			out.fit_across(pbd::overlay_canvas::select_line);
			const f32 share = band.total ? static_cast<f32>(std::min(band.frames, band.total)) / static_cast<f32>(band.total) : 0.f;
			if (band_visible && !costume.open)
				countdown_band(out, type, utf8_to_u32string(band.title), two_digits(band.seconds), utf8_to_u32string(band.detail), band.detail_waiting, share);
			if (band_visible && !band.hint.empty())
			{
				constexpr f32 hint_top = 98.f, hint_bottom = 126.f, hint_centre = (hint_top + hint_bottom) / 2.f;
				const rich_style hint_style{type.body, text_2, 16.f};
				const f32 hint_w = rich_text(nullptr, atlas, hint_style, 0.f, hint_centre, band.hint);
				const auto hint_band = centred_band(hint_w);
				band_strip(out, layer::b_under, rgb(0x0B0304, .74f), hint_band.left, hint_band.right, hint_top, hint_bottom);
				rich_text(&out, atlas, hint_style, hint_band.text(), hint_centre, band.hint);
			}
			pbd_ui::costume::draw(out, atlas, type, costume);
			out.flush(m_compiled);
		}

		compiled_resource pbd_select_band_overlay::get_compiled()
		{
			if (Emu.IsStopped())
				return {};
			// A changed band is rebuilt before it is composed, so a band hidden after the last update never shows another frame.
			update(0);
			if (!visible)
				return {};
			return m_compiled;
		}

		void pbd_vs_cards_overlay::init()
		{
			pbd_ui::preload_fonts();
			pbd_ui::notices::type();
			pbd_ui::assets::get();
			m_compiled.clear();
			m_revision = ~u64{0};
			visible = false;
		}

		void pbd_vs_cards_overlay::update(u64)
		{
			if (Emu.IsStopped())
			{
				visible = false;
				m_compiled.clear();
				return;
			}
			// The session publishes new cards only when a drawn value changed, so the draw list is rebuilt at most once a boundary.
			const u64 revision = pbd::vs_cards::revision(), text_revision = font::text_revision(),
			          picture_revision = pbd::notice_art::revision();
			if (revision == m_revision && text_revision == m_text_revision && picture_revision == m_picture_revision)
				return;
			m_revision = revision;
			m_text_revision = text_revision;
			m_picture_revision = picture_revision;
			refresh(pbd::vs_cards::load());
		}

		void pbd_vs_cards_overlay::refresh(const pbd::vs_cards::snapshot& cards)
		{
			using namespace pbd_ui;
			namespace at = pbd::set_notices::layout;
			m_compiled.clear();
			visible = cards.visible && cards.generation == static_cast<u64>(Emu.GetEmulationIdentifier());
			m_over_cover = cards.over_cover;
			if (!visible)
				return;
			// The score and the set's length in the middle (no game number: the score says it and the game prints its own), and over
			// a card the stock stake word when this game can end the set that way for that player. Over a watcher's cover,
			// which hides the game's VS screen, the foot is darkened a little and each card shows where the cover showed it. Over
			// the stock VS screen its portraits already carry the names and plates, so nothing covers them: the score sits in
			// the gap between the game's two W/L bars, the length under them and each stake word just above the game's name bar.
			layer out;
			const auto& p = at::picture();
			if (cards.over_cover)
				out.image(layer::b_under, &notices::shades::get().bottom, rgb(0xFFFFFF, .75f), p.left, 570.f, p.right, virtual_height);
			if (cards.games)
				notices::score(out, 640.f, at::vs_score_y, (*cards.games)[0], (*cards.games)[1], at::vs_score_em);
			notices::caption(out, 640.f, at::vs_caption_y, pbd::set_notices::first_to_caption(cards.first_to), notices::align::centre);
			for (u32 side = 0; side < 2; side++)
			{
				const auto& card = cards.cards[side];
				const f32 edge = side ? p.margin_right() : p.margin_left();
				if (cards.over_cover)
					notices::card(out, {card.character, card.name, card.shown}, edge, side ? notices::align::right : notices::align::left, at::card_caption_y,
						at::card_name_y, at::card_plate_top);
				notices::draw_stake(out, card.stake, edge, cards.over_cover ? at::vs_stake_top : at::vs_game_stake_top, side == 1);
			}
			out.flush(m_compiled);
		}

		compiled_resource pbd_vs_cards_overlay::get_compiled()
		{
			if (Emu.IsStopped())
				return {};
			// Changed cards are rebuilt before they are composed, so cards hidden after the last update never show another frame.
			update(0);
			// A watcher's in-game menu (Esc) dims the screen and puts its help line and control bar along the bottom, over the
			// cards' text; the cards give way to it as the watcher's own screen does. A lobby set has no such menu.
			if (!visible || pbd::settings_menu::shown())
				return {};
			// Apply the view to the cached cards. Over the cover these are the only fighter names.
			const auto generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			namespace hud_view = pbd::watch_view;
			const bool applied = hud_view::applies(pbd::replay_viewer::presentation.enabled.load(std::memory_order_relaxed),
				pbd::spectator::active(generation), pbd::spectator::broadcast_active(generation));
			if (!hud_view::cards_on(hud_view::effective(hud_view::current(), applied), m_over_cover))
				return {};
			return m_compiled;
		}

		void pbd_notice_overlay::init()
		{
			pbd_ui::notices::type();
			pbd_ui::assets::get();
			m_compiled.clear();
			m_pill.clear();
			m_revision = ~u64{0};
			visible = false;
		}

		void pbd_notice_overlay::update(u64)
		{
			if (Emu.IsStopped())
			{
				visible = false;
				m_compiled.clear();
				m_pill.clear();
				return;
			}
			// The session publishes a new snapshot only when a drawn value changed, so the draw list is rebuilt at most once a boundary.
			const u64 revision = pbd::set_notices::revision(), text_revision = font::text_revision(),
			          picture_revision = pbd::notice_art::revision();
			if (revision == m_revision && text_revision == m_text_revision && picture_revision == m_picture_revision)
				return;
			m_revision = revision;
			m_text_revision = text_revision;
			m_picture_revision = picture_revision;
			refresh(pbd::set_notices::load());
		}

		void pbd_notice_overlay::refresh(const pbd::set_notices::snapshot& set)
		{
			using namespace pbd_ui;
			namespace at = pbd::set_notices::layout;
			m_compiled.clear();
			m_pill.clear();
			visible = set.active && set.generation == static_cast<u64>(Emu.GetEmulationIdentifier());
			if (!visible)
				return;
			// The lettering is set the first time the set shows a placing player (on the loading cover), never in the middle of
			// an intro: setting the pill's words takes a few frames' time on this thread.
			for (const auto& side : set.sides)
				if (side.shown.shown == notices::plate::kind::placing && set.mode == pbd::set_notices::set_mode::ranked)
				{
					notices::pill_letters();
					notices::placing_letters(side.shown.done, side.shown.total);
				}
			// The gold pill at the stock pill slot on a placing player's intro; nothing without its picture. It has its own draw
			// list, so a view can leave it out without a new snapshot.
			if (pbd::set_notices::intro_pill(set) && notices::picture(pbd::notice_art::picture::placement_match))
			{
				layer pill;
				notices::draw_pill(pill, at::pill_x, at::pill_y, at::pill_w, at::pill_h);
				pill.flush(m_pill);
			}
			layer out;
			// The placement plate over the game's rank 0 plate while the game draws it, where this player's picture shape puts
			// that plate; without the stone the game's plate stays.
			const auto& p = at::picture();
			if (notices::picture(pbd::notice_art::picture::placement_stone))
				for (u32 side = 0; side < 2; ++side)
					if (pbd::set_notices::life_plate(set, side))
						notices::draw_plate(out, set.sides[side].shown, side ? p.plate_right - at::placing_w : p.plate_left, p.plate_top, at::placing_w,
							at::placing_h);
			out.flush(m_compiled);
			visible = !m_compiled.draw_commands.empty() || !m_pill.draw_commands.empty();
		}

		compiled_resource pbd_notice_overlay::get_compiled()
		{
			if (Emu.IsStopped())
				return {};
			// A changed snapshot is rebuilt before it is composed, so a notice the fight has left never shows another frame.
			update(0);
			// The in-game menu (Esc) dims the screen over the fight; the notices give way to it.
			if (!visible || pbd::settings_menu::shown())
				return {};
			// Over a replay the pill follows the view's Overlay group from the next frame; the plate always draws.
			namespace hud_view = pbd::watch_view;
			const bool applied = hud_view::applies(pbd::replay_viewer::presentation.enabled.load(std::memory_order_relaxed), false,
				pbd::spectator::broadcast_active(static_cast<u64>(Emu.GetEmulationIdentifier())));
			if (m_pill.draw_commands.empty() || !hud_view::overlay_on(hud_view::effective(hud_view::current(), applied)))
				return m_compiled;
			auto both = m_pill;
			both.add(m_compiled);
			return both;
		}

		// The search line: eight dots turning once a second, SEARCHING in the display face, the mode (with the fighter's
		// placement count in a Ranked search, the count in gold) and the time searched in the display face, as one prompt-style
		// line with no box. The time keeps the width of "88:88", so the line does not move as the seconds count.
		static void draw_search_line(pbd_ui::layer& out, const pbd_ui::atlas_ref& atlas, const pbd::search_badge::search& search,
			pbd::search_badge::place at, u64 now_ms)
		{
			using namespace pbd_ui;
			const auto& f = notices::type();
			if (!f.prompt || !f.line)
				return;
			constexpr f32 gap = 12.f, icon = 18.f;
			const bool ranked = search.mode == pbd::search_badge::search_mode::ranked;
			const auto words = pbd::set_notices::search_words(ranked, search.placement ?
																		  std::optional(std::pair{search.placement->done, search.placement->total}) :
																		  std::nullopt);
			const auto mode = utf8_to_u32string(words.mode), count = utf8_to_u32string(words.count);
			const auto time = utf8_to_u32string(pbd::search_badge::elapsed(search.started_ms, now_ms));
			const auto title = std::u32string(U"SEARCHING");
			const f32 tag_scale = notices::scale_for(f.row, 14.f), time_scale = notices::scale_for(f.row_end, 17.f);
			// The mode at the prompts' 15, the size of the other words along the foot.
			const f32 mode_scale = notices::scale_for(f.line, 15.f);
			const f32 title_w = notices::tracked(nullptr, f.row, text_1, 0.f, at.centre, title, tag_scale, .24f);
			const f32 mode_w = (text_width(f.line, mode) + text_width(f.line, count)) * mode_scale;
			const f32 time_box = f.row_end ? text_width(f.row_end, U"88:88") * time_scale : 0.f;
			const f32 width = icon + gap + title_w + gap + mode_w + gap + time_box;
			f32 x = at.right_aligned ? at.x - width : at.x;
			const f32 centre = at.centre;
			const f32 icon_x = x + icon / 2.f;
			const u64 head = now_ms / 125 % 8;
			for (u64 i = 0; i < 8; i++)
			{
				const f32 angle = static_cast<f32>(i) * 0.7853982f;
				const f32 alpha = std::max(.16f, 1.f - .12f * static_cast<f32>((head + 8 - i) % 8));
				const f32 dot_x = icon_x + 6.4f * std::sin(angle) - 1.6f, dot_y = centre - 6.4f * std::cos(angle) - 1.6f;
				out.sprite(atlas, pbd::glyphs::rec_dot, dot_x, dot_y, 3.2f, rgb(0xE9EEED, alpha));
			}
			x += icon + gap;
			notices::tracked(&out, f.row, rgb(0x000000, .8f), x + 1.f, centre + 1.f, title, tag_scale, .24f);
			x += notices::tracked(&out, f.row, text_1, x, centre, title, tag_scale, .24f) + gap;
			const auto shadowed = [&](font* face, color4f ink, std::u32string_view text, f32 scale = 1.f)
			{
				const f32 base = baseline(face, centre, scale);
				out.text(face, rgb(0x000000, .8f), x + 1.f, base + 1.5f, text, scale);
				x += out.text(face, ink, x, base, text, scale);
			};
			shadowed(f.line, text_2, mode, mode_scale);
			if (!count.empty())
				shadowed(f.line, rgb(0xFFD24A), count, mode_scale);
			x += gap;
			if (f.row_end)
				shadowed(f.row_end, text_1, time, time_scale);
		}

		void pbd_search_overlay::init()
		{
			pbd_ui::preload_fonts();
			pbd_ui::notices::type();
			pbd_ui::assets::get();
			m_compiled.clear();
			visible = false;
		}

		void pbd_search_overlay::update(u64)
		{
			using namespace pbd_ui;
			const auto search = pbd::search_badge::load();
			const auto panel = pbd::game_overlay::load();
			visible = !Emu.IsStopped() && pbd::search_badge::shows(search, panel.visible && !panel.practice);
			m_compiled.clear();
			if (!visible)
				return;
			const auto practice = pbd::practice::load();
			layer out;
			out.fit_across(practice.native_menu ? pbd::overlay_canvas::menu_line : pbd::overlay_canvas::search_line);
			draw_search_line(out, atlas_ref::pick(m_output_scale * fitted_scale(), pbd_xbox_glyphs()), search, pbd::search_badge::placement(practice.native_menu),
				pbd::unix_ms());
			out.flush(m_compiled);
		}

		compiled_resource pbd_search_overlay::get_compiled()
		{
			if (!visible || Emu.IsStopped())
				return {};
			return m_compiled;
		}
	} // namespace overlays
} // namespace rsx
