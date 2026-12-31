#include "stdafx.h"
#include "pbd_overlays.h"
#include "pbd_notice_drawing.h"
#include "pbd_practice_menu_drawing.h"
#include "pbd_challenger_drawing.h"
#include "pbd_lobby_panel_drawing.h"
#include "Emu/PBD/core/practice/pbd_practice_mouse.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"

// The full-screen host panel: the launcher's lobby menus and Practice's pause menu.

namespace rsx
{
	namespace overlays
	{
		void pbd_game_menu_overlay::init()
		{
			// The fonts and atlas are prepared here, off the present thread's first menu frame.
			pbd_ui::preload_fonts();
			pbd_ui::notices::type();
			pbd_ui::assets::get();
			m_native_compiled.clear();
			visible = false;
		}

		void pbd_game_menu_overlay::refresh_now()
		{
			m_snapshot = pbd::game_overlay::load();
			const auto choose = [&](const pbd::practice::menu_state& menu)
			{
				return pbd::game_overlay::choose_draw(m_snapshot, menu.open, menu.generation);
			};
			auto draw = choose(pbd::practice::open_menu());
			pbd::practice::snapshot practice;
			if (draw == pbd::game_overlay::menu_draw::practice)
			{
				// The menu may have closed since.
				practice = pbd::practice::load();
				draw = choose({practice.active && practice.native_menu, practice.menu_generation});
			}
			const bool native = draw == pbd::game_overlay::menu_draw::practice;
			const bool shown = draw != pbd::game_overlay::menu_draw::hidden && !Emu.IsStopped();
			visible = shown;
			if (!shown || !native)
				pbd::practice::mouse::publish({});
			if (!shown)
				return;
			if (native)
				refresh_native(practice);
			else
				refresh_lobby();
		}

		namespace menu = pbd::game_overlay;
		using namespace pbd_ui;

		void pbd_game_menu_overlay::refresh_lobby()
		{
			const auto atlas = pbd_ui::atlas_ref::pick(m_output_scale, pbd_xbox_glyphs());
			if (m_snapshot.kind == menu::panel_kind::challenger)
			{
				pbd_ui::draw_challenger(m_native_compiled, m_snapshot, atlas);
				return;
			}
			// The notices' view of the set, when the session composed one for this emulation.
			auto set = pbd::set_notices::load();
			if (set.generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
				set = {};
			// Set complete's counter flip plays once, from the first frame that shows the rated count.
			const u64 now_ms = pbd::steady_ms();
			const u64 key = pbd::set_notices::flip_key(m_snapshot);
			if (key && key != m_flip_key)
			{
				m_flip_key = key;
				m_flip_started_ms = now_ms;
			}
			pbd_ui::draw_lobby_panel(m_native_compiled, m_snapshot, set, atlas, key ? now_ms - m_flip_started_ms : 0);
		}

		void pbd_game_menu_overlay::refresh_native(const pbd::practice::snapshot& practice)
		{
			pbd_ui::assets::get();
			static const pbd_ui::fonts type = pbd_ui::preload_fonts();
			const auto device = pbd::controllers::read_display();
			auto atlas = pbd_ui::atlas_ref::pick(m_output_scale * pbd_ui::fitted_scale(), pbd_xbox_glyphs(device));
			atlas.shown = &device;
			pbd_ui::draw_practice_menu(m_native_compiled, m_snapshot, practice, type, atlas);
		}

		void pbd_game_menu_overlay::update(u64 timestamp_us)
		{
			if (Emu.IsStopped())
			{
				visible = false;
				return;
			}
			if (timestamp_us >= m_next_refresh_us)
			{
				// Match the input owner's sub-frame command poll; visible choices should not trail controller ownership. The lobby
				// band drains with each rebuild.
				m_next_refresh_us = timestamp_us + 8000;
				refresh_now();
			}
		}

		compiled_resource pbd_game_menu_overlay::get_compiled()
		{
			if (!visible || Emu.IsStopped())
				return {};
			return m_native_compiled;
		}
	} // namespace overlays
} // namespace rsx
