#include "stdafx.h"
#include "pbd_overlays.h"
#include "pbd_overlay_drawing.h"
#include "pbd_notice_drawing.h"
#include "Emu/PBD/core/display/pbd_match_indicator_layout.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/RSX/Overlays/overlay_manager.h"
#include "Emu/Io/pad_config.h"
#include "Emu/PBD/core/display/pbd_settings_run.h"
#include "Emu/PBD/core/match/pbd_set_channel.h"
#include "Emu/PBD/core/practice/pbd_advantage_tone.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_model.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"

#include <algorithm>

// The PBD overlays' creation order and the helpers they share.

namespace rsx
{
	namespace overlays
	{
		bool pbd_net_overlay_wanted()
		{
			// The renderer setting can change on a new boot even when all environment switches are identical.
			const bool native_ui = g_cfg.misc.use_native_interface.get();
			static pbd::configuration::decoded_switch<bool> wanted[2];
			return wanted[native_ui].get([native_ui](const auto&)
				{
					const auto& decision = pbd::live_stats::net_decision();
					if (decision.compact)
						rsx_log.notice("Showing both input delays during the set");
					else if (decision.why == pbd::live_stats::note::on)
						rsx_log.notice("PBD_NET_OVERLAY=1: connection line on (captured frames never show it)");
					else if (decision.why != pbd::live_stats::note::none)
						rsx_log.warning("PBD_NET_OVERLAY off (%s%s)", pbd::live_stats::describe(decision.why), decision.variable ? decision.variable : "");
					if (decision.show() && !native_ui)
					{
						rsx_log.warning("PBD_NET_OVERLAY ignored: native UI off");
						return false;
					}
					return decision.show();
				});
		}

		// The active controller selects Xbox plates for Xbox and Steam Deck, PlayStation plates otherwise. Without an active
		// controller, PBD_PRACTICE_GLYPHS overrides the first player's XInput/PlayStation fallback.
		bool pbd_xbox_glyphs(const pbd::controllers::display& shown)
		{
			if (shown.active)
				return pbd_ui::xbox_plates(shown);
			if (const char* forced = pbd::configuration::current().find("PBD_PRACTICE_GLYPHS"); forced && *forced)
				return std::string_view(forced) == "xbox";
#ifdef _WIN32
			return g_cfg_input.player[0]->handler.get() == pad_handler::xinput;
#else
			return false;
#endif
		}

		// The label of an Attack Info or Frame Data row, drawn at the left of a cell whose value is right-aligned in the
		// same room. The full label shows while the value leaves space for it; a longer value takes the line's short label,
		// and whichever label is left is cut to the space that remains, so the value never runs into it.
		static std::u32string panel_label(font* f, const pbd::practice::panel_line& line, f32 room)
		{
			constexpr f32 gap = 8.f;
			const f32 space = room - gap;
			const auto full = utf8_to_u32string(line.label);
			if (line.short_label.empty() || pbd_ui::text_width(f, full) <= space)
				return pbd_ui::fit_text(f, full, space);
			return pbd_ui::fit_text(f, utf8_to_u32string(line.short_label), space);
		}

		static color4f advantage_colour(pbd::practice::advantage_tone tone)
		{
			using namespace pbd_ui;
			using pbd::practice::advantage_tone;
			switch (tone)
			{
			case advantage_tone::green:
				return rgb(0x72D68C);
			case advantage_tone::yellow:
				return rgb(0xF2DD6E);
			case advantage_tone::orange:
				return rgb(0xF59A52);
			case advantage_tone::red:
				return crimson;
			default:
				return text_1;
			}
		}

		// The value, right-aligned: a frame advantage in the colour of its tone, and the part the line marks in gold.
		static void panel_value(pbd_ui::layer& out, font* f, const pbd::practice::panel_line& line, std::u32string_view value, f32 x, f32 y)
		{
			using namespace pbd_ui;
			color4f tint = line.value == pbd::practice::unknown_value ? text_3 : text_1;
			if (line.advantage && line.value != pbd::practice::unknown_value)
				tint = advantage_colour(pbd::practice::advantage_tone_of(line.value));
			const usz marked_at = std::min<usz>(line.marked_at, value.size());
			const usz marked_size = std::min<usz>(line.marked_size, value.size() - marked_at);
			if (!marked_size)
			{
				out.draw_text(f, tint, x, y, value);
				return;
			}
			const std::u32string_view whole = value, head = whole.substr(0, marked_at), mark = whole.substr(marked_at, marked_size);
			const f32 mark_x = x + text_width(f, head);
			out.draw_text(f, tint, x, y, head);
			out.draw_text(f, gold, mark_x, y, mark);
			out.draw_text(f, tint, mark_x + text_width(f, mark), y, whole.substr(marked_at + marked_size));
		}

		// Attack Info or Frame Data over the fight, the same in Practice and in a replay: a light colourless shade keeps the
		// words readable without tinting the picture.
		void pbd_panel(pbd_ui::layer& out, font* f, const pbd::practice::panel_rect& rect, std::span<const pbd::practice::panel_line> lines)
		{
			using namespace pbd_ui;
			constexpr f32 inset = 11.f;
			out.rect(layer::b_under, rgb(0x000000, .34f), rect.x, rect.y, rect.w, rect.h);
			out.rect(layer::b_lines, top_edge, rect.x, rect.y, rect.w, 1.f);
			out.rect(layer::b_lines, hairline, rect.x, rect.y + rect.h - 1.f, rect.w, 1.f);
			for (usz i = 0; i < lines.size(); i++)
			{
				const auto cell = pbd::practice::panel_line_rect(rect, i, lines.size());
				const f32 base = baseline(f, cell.y + cell.h / 2.f);
				const auto value = utf8_to_u32string(lines[i].value);
				const f32 width = text_width(f, value);
				out.draw_text(f, text_2, cell.x + inset, base, panel_label(f, lines[i], cell.w - 2.f * inset - width));
				panel_value(out, f, lines[i], value, cell.x + cell.w - inset - width, base);
			}
		}

		u16 pbd_overlay::get_virtual_width() const
		{
			return static_cast<u16>(pbd::overlay_canvas::shown(pbd::display_shape::requested()).width);
		}

		void pbd_scaled_overlay::set_render_viewport(u16 width, u16 height)
		{
			if (width && height)
				m_output_scale = std::min(static_cast<f32>(width) / get_virtual_width(), height / pbd::overlay_canvas::height);
		}

		// One renderer for local Practice and the confirmed match channel. Never fall back to an installed font.
		struct pbd_match_overlay final : pbd_scaled_overlay
		{
			void init()
			{
				visible = false;
				m_practice = pbd::practice::requested();
				// A held game can bind its picture directory later. Leave the shared reader available in that case.
				if (const auto* folder = pbd::configuration::current().find("PBD_NOTICE_ART"); folder && *folder)
					pbd::notice_art::load();
			}

			~pbd_match_overlay() override
			{
				if (m_practice)
					pbd::practice::punish::font_ready.store(false, std::memory_order_release);
			}

			void update(u64) override
			{
				visible = false;
				if (Emu.IsStopped() || (!m_practice && !pbd::match_indicators::display::enabled(pbd::match_indicators::output.token())))
					return;
				if (!pbd::try_optional([&]
						{
							refresh();
						}))
				{
					m_previous.reset();
					if (m_practice)
						pbd::practice::punish::font_ready.store(false, std::memory_order_release);
				}
			}

			compiled_resource get_compiled() override
			{
				if (visible && !Emu.IsStopped())
				{
					try
					{
						return m_compiled;
					}
					catch (...)
					{
						// A lost overlay frame never stops presentation.
					}
				}
				return {};
			}

		private:
			using block = pbd::match_indicators::block;
			bool m_practice = false;
			u64 m_revision = 0;
			const image_info* m_image = nullptr;
			std::optional<pbd::match_indicators::font3::sheet> m_sheet;
			std::optional<block> m_previous;
			compiled_resource m_compiled{};

			block current() const
			{
				if (!m_practice)
					return {pbd::match_indicators::output.read()};
				// Read only the small result and the two history switches under the snapshot's existing lock.
				auto& shared = pbd::practice::state();
				std::lock_guard lock(shared.mutex);
				if (!pbd::practice::punish::replacing.load(std::memory_order_acquire))
					return {};
				return pbd::match_indicators::training(shared.current.indicators, pbd::practice::shown_displays(shared.current).command_history);
			}

			void refresh()
			{
				namespace art = pbd::notice_art;
				namespace mask = pbd::match_indicators::font3;
				if (!m_image)
				{
					const auto revision = art::revision();
					if (m_revision == revision)
						return;
					m_revision = revision;
					m_image = pbd_ui::notices::picture(art::picture::match_font);
					if (m_image && m_image->w == mask::width && m_image->h == mask::height && m_image->channels == 4)
						m_sheet = mask::measure(m_image->as_span());
				}
				if (!m_sheet)
					return;
				if (m_practice)
					pbd::practice::punish::font_ready.store(true, std::memory_order_release);
				const block view = current();
				if (view.sides == pbd::match_indicators::picture{})
					return;
				if (!m_previous || *m_previous != view)
				{
					pbd_ui::layer out;
					mask::draw_match_font3(*m_sheet, view, pbd::display_shape::requested(), [&](const mask::quad& q)
						{
							const auto& box = q.source;
							constexpr f32 u = 1.f / mask::width, v = 1.f / mask::height;
							out.image(pbd_ui::layer::b_sprites, m_image, pbd_ui::rgb(q.rgb), q.x, q.y, q.x + q.w, q.y + q.h,
								box.x * u, box.y * v, (box.x + box.w) * u, (box.y + box.h) * v);
						});
					m_compiled.clear();
					out.flush(m_compiled);
					m_previous = view;
				}
				visible = true;
			}
		};

		// Creates the overlay when it is wanted and does not exist yet.
		template <typename Overlay>
		static void create_missing(display_manager& manager, bool wanted)
		{
			if (!wanted || manager.get<Overlay>())
				return;
			auto created = manager.create<Overlay>();
			std::lock_guard lock(manager);
			created->init();
		}

		void create_pbd_overlays(display_manager& manager, bool net_wanted)
		{
			const bool practice = pbd::practice::requested();
			const bool spectator = pbd::spectator::watch_capable();
			const bool set_screens = pbd::set_channel::set_screens_requested();
			create_missing<pbd_practice_overlay>(manager, practice);
			pbd::try_optional([&]
				{
					create_missing<pbd_match_overlay>(manager, pbd::settings_menu::available());
				});
			create_missing<pbd_clip_overlay>(manager, true);
			create_missing<pbd_corner_chat_overlay>(manager, pbd::corner_chat::requested() || spectator);
			create_missing<pbd_spectator_overlay>(manager, spectator);
			// Held games bind their set after renderer startup, so reserve the costume layer for standby as well.
			// Create it before the menu overlay so menu panels and waiting modals remain above it.
			create_missing<pbd_select_band_overlay>(manager,
				pbd::costume_panel::requested(set_screens, practice, pbd::session_mode::customize(), pbd::session_mode::offline_versus()));
			// The VS cards: a lobby set has the launcher's card data, and so does a watcher (its watch_ui), whose cards draw
			// while the watched game passes its VS screen, over the cover when it is up (pbd::vs_cards::watch_over_cover). A game
			// held ready for a set gets them too, since it binds the set only after this. Before the menu overlay, like the
			// band, and after the spectator overlay, so they draw above the cover.
			create_missing<pbd_vs_cards_overlay>(manager, set_screens || spectator);
			// The same Ranked notices draw over live sets and saved replays, including games held before their file binds.
			// Before the menu overlay, like the cards; without a published notice they remain invisible.
			create_missing<pbd_notice_overlay>(manager, set_screens || pbd::direct_match::requested());
			create_missing<pbd_game_menu_overlay>(manager, pbd::game_overlay::requested() || practice);
			// After the menu overlay, so the search line stays on screen over Practice's pause menu.
			create_missing<pbd_search_overlay>(manager, pbd::game_overlay::requested());
			// After the menu overlay, so the waits draw above the lobby's loading cover.
			create_missing<pbd_wait_overlay>(manager, pbd::session_wait::requested());
			create_missing<pbd_net_overlay>(manager, net_wanted);
			create_missing<pbd_replay_overlay>(manager, pbd::replay_viewer::requested() && !pbd::live_stats::frames_captured());
			// Last of the PBD overlays, so the in-game Settings menu draws over every other one.
			create_missing<pbd_settings_overlay>(manager, pbd::settings_menu::available());
		}
	} // namespace overlays
} // namespace rsx
