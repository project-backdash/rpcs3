#include "stdafx.h"
#include "pbd_overlays.h"
#include "overlay_pbd_draw.h"
#include "Emu/RSX/Overlays/overlay_manager.h"
#include "Emu/Io/pad_config.h"
#include "Emu/PBD/core/match/pbd_set_channel.h"
#include "Emu/PBD/emulator/match/pbd_direct_match.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"

// The PBD overlays' creation order and the helpers they share.

namespace rsx
{
	namespace overlays
	{
		// Net overlay: decided and logged once per process.
		bool pbd_net_overlay_wanted()
		{
			static const bool wanted = []
			{
				const auto& decision = ::pbd::live_stats::net_process_decision();
				if (decision.compact)
					rsx_log.notice("Showing both input delays during the set");
				else if (decision.why == ::pbd::live_stats::note::on)
					rsx_log.notice("PBD_NET_OVERLAY=1: connection line on (host-side only; frame-gate captures force it off)");
				else if (decision.why != ::pbd::live_stats::note::none)
					rsx_log.warning("PBD_NET_OVERLAY off (%s%s)", ::pbd::live_stats::describe(decision.why), decision.variable ? decision.variable : "");
				if (decision.show() && !g_cfg.misc.use_native_interface)
				{
					rsx_log.warning("PBD_NET_OVERLAY ignored: native UI off");
					return false;
				}
				return decision.show();
			}();
			return wanted;
		}

		// The active controller selects Xbox plates for Xbox and Steam Deck, PlayStation plates otherwise. Without an active
		// controller, PBD_PRACTICE_GLYPHS overrides the first player's XInput/PlayStation fallback.
		bool pbd_xbox_glyphs()
		{
			const auto live = ::pbd::controllers::read_display();
			if (live.active)
				return live.family == "xbox" || live.family == "steamdeck";
			static const int forced = []
			{
				const char* value = ::pbd::configuration::current().find("PBD_PRACTICE_GLYPHS");
				if (!value || !*value)
					return -1;
				return std::string_view(value) == "xbox" ? 1 : 0;
			}();
			if (forced >= 0)
				return forced == 1;
#ifdef _WIN32
			return g_cfg_input.player[0]->handler.get() == pad_handler::xinput;
#else
			return false;
#endif
		}

		// The label of an Attack Info or Frame Data row, drawn at the left of a cell whose value is right-aligned in the
		// same room. The full label shows while the value leaves space for it; a longer value takes the line's short label,
		// and whichever label is left is cut to the space that remains, so the value never runs into it.
		std::u32string pbd_panel_label(font* f, const ::pbd::practice::panel_line& line, std::string_view label, f32 room)
		{
			constexpr f32 gap = 8.f;
			const f32 space = room - gap - pbd::text_width(f, utf8_to_u32string(line.value));
			const auto full = utf8_to_u32string(label);
			if (line.short_label.empty() || pbd::text_width(f, full) <= space)
				return pbd::fit_text(f, full, space);
			return pbd::fit_text(f, utf8_to_u32string(line.short_label), space);
		}

		// Practice and replay share the value's tone and gold marking for the chosen reaction branch.
		void pbd_panel_value(pbd::layer& out, font* f, const ::pbd::practice::panel_line& line, f32 right, f32 y)
		{
			using namespace pbd;
			color4f tint = line.value == ::pbd::practice::unknown_value ? text_3 : text_1;
			if (line.label == "Frame Advantage" && line.value != ::pbd::practice::unknown_value)
				tint = advantage_colour(::pbd::practice::advantage_tone_of(line.value));
			const auto value = utf8_to_u32string(line.value);
			const f32 x = right - text_width(f, value);
			const usz marked_at = std::min<usz>(line.marked_at, value.size());
			const usz marked_size = std::min<usz>(line.marked_size, value.size() - marked_at);
			if (!marked_size)
			{
				out.text(f, tint, x, y, value);
				return;
			}
			const std::u32string_view whole = value, head = whole.substr(0, marked_at), mark = whole.substr(marked_at, marked_size);
			const f32 mark_x = x + text_width(f, head);
			out.text(f, tint, x, y, head);
			out.text(f, gold, mark_x, y, mark);
			out.text(f, tint, mark_x + text_width(f, mark), y, whole.substr(marked_at + marked_size));
		}

		void create_pbd_overlays(display_manager& manager, bool net_wanted)
		{
			if (::pbd::practice::requested() && !manager.get<rsx::overlays::pbd_practice_overlay>())
			{
				auto practice_overlay = manager.create<rsx::overlays::pbd_practice_overlay>();
				std::lock_guard lock(manager);
				practice_overlay->init();
			}
			if (!manager.get<rsx::overlays::pbd_clip_overlay>())
			{
				auto clip_overlay = manager.create<rsx::overlays::pbd_clip_overlay>();
				std::lock_guard lock(manager);
				clip_overlay->init();
			}
			const bool spectator = ::pbd::spectator::watch_capable();
			if ((::pbd::corner_chat::requested() || spectator) && !manager.get<rsx::overlays::pbd_corner_chat_overlay>())
			{
				auto chat_overlay = manager.create<rsx::overlays::pbd_corner_chat_overlay>();
				std::lock_guard lock(manager);
				chat_overlay->init();
			}
			if (spectator && !manager.get<rsx::overlays::pbd_spectator_overlay>())
			{
				auto watch_overlay = manager.create<rsx::overlays::pbd_spectator_overlay>();
				std::lock_guard lock(manager);
				watch_overlay->init();
			}
			// Held games bind their set after renderer startup, so reserve the costume layer for standby as well.
			// Create it before the menu overlay so menu panels and waiting modals remain above it.
			if (::pbd::costume_panel::requested(::pbd::set_channel::set_screens_requested(), ::pbd::practice::requested(), ::pbd::session_mode::customize(), ::pbd::session_mode::offline_versus()) &&
				!manager.get<rsx::overlays::pbd_select_band_overlay>())
			{
				auto band_overlay = manager.create<rsx::overlays::pbd_select_band_overlay>();
				std::lock_guard lock(manager);
				band_overlay->init();
			}
			// The VS cards: a lobby set has the launcher's card data, and so does a watcher (its watch_ui), whose cards draw
			// while the watched game passes its VS screen, over the cover when it is up (pbd::vs_cards::watch_over_cover). A game
			// held ready for a set gets them too, since it binds the set only after this. Before the menu overlay, like the
			// band, and after the spectator overlay, so they draw above the cover.
			if ((::pbd::set_channel::set_screens_requested() || spectator) && !manager.get<rsx::overlays::pbd_vs_cards_overlay>())
			{
				auto cards_overlay = manager.create<rsx::overlays::pbd_vs_cards_overlay>();
				std::lock_guard lock(manager);
				cards_overlay->init();
			}
			// The same Ranked notices draw over live sets and saved replays, including games held before their file binds.
			// Before the menu overlay, like the cards; without a published notice they remain invisible.
			if ((::pbd::set_channel::set_screens_requested() || pbd_direct_match::requested()) && !manager.get<rsx::overlays::pbd_notice_overlay>())
			{
				auto notice_overlay = manager.create<rsx::overlays::pbd_notice_overlay>();
				std::lock_guard lock(manager);
				notice_overlay->init();
			}
			if ((::pbd::game_overlay::requested() || ::pbd::practice::requested()) && !manager.get<rsx::overlays::pbd_game_menu_overlay>())
			{
				auto menu_overlay = manager.create<rsx::overlays::pbd_game_menu_overlay>();
				std::lock_guard lock(manager);
				menu_overlay->init();
			}
			// After the menu overlay, so the search line stays on screen over Practice's pause menu.
			if (::pbd::game_overlay::requested() && !manager.get<rsx::overlays::pbd_search_overlay>())
			{
				auto search_overlay = manager.create<rsx::overlays::pbd_search_overlay>();
				std::lock_guard lock(manager);
				search_overlay->init();
			}
			// After the menu overlay, so the waits draw above the lobby's loading cover.
			if (::pbd::session_wait::requested() && !manager.get<rsx::overlays::pbd_wait_overlay>())
			{
				auto wait_overlay = manager.create<rsx::overlays::pbd_wait_overlay>();
				std::lock_guard lock(manager);
				wait_overlay->init();
			}
			if (net_wanted && !manager.get<rsx::overlays::pbd_net_overlay>())
			{
				auto net_overlay = manager.create<rsx::overlays::pbd_net_overlay>();
				std::lock_guard lock(manager);
				net_overlay->init();
			}

			// Last of the PBD overlays, so the in-game Settings menu draws over every other one.
			if (::pbd::settings_menu::available() && !manager.get<rsx::overlays::pbd_settings_overlay>())
			{
				auto settings_overlay = manager.create<rsx::overlays::pbd_settings_overlay>();
				std::lock_guard lock(manager);
				settings_overlay->init();
			}
		}
	} // namespace overlays
} // namespace rsx
