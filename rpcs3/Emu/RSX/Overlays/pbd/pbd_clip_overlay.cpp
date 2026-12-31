#include "stdafx.h"
#include "pbd_overlays.h"
#include "pbd_clip_drawing.h"
#include "Emu/PBD/core/match/pbd_spectator_ui.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"

// The clip toast over the fight, in any mode (pbd_clip_drawing.h).

namespace rsx
{
	namespace overlays
	{
		void pbd_clip_overlay::init()
		{
			// The fonts and atlas are prepared here, off the present thread's first toast.
			pbd_ui::preload_fonts();
			pbd_ui::assets::get();
			m_compiled.clear();
			visible = false;
			// The toast reports on the recording itself, so the recorded frames leave it out.
			screen_only = true;
		}

		void pbd_clip_overlay::update(u64)
		{
			m_compiled.clear();
			const auto toast = pbd::clips::hud::current();
			const u64 now = pbd::steady_ms();
			const bool due = toast.kind != pbd::clips::hud::toast_kind::none && now >= toast.at_ms;
			visible = due && pbd::clips::hud::frame_at(now - toast.at_ms).shown && !Emu.IsStopped();
			if (!visible)
				return;
			// A watcher's turn in the lobby draws its band over the toast's slot, after this overlay, so the toast sits under it.
			const bool turn = pbd::spectator_ui::turn_published(static_cast<u64>(Emu.GetEmulationIdentifier()));
			const auto at = pbd::clips::hud::frame_at(now - toast.at_ms, turn);
			// Rebuilt every frame while it shows: it fades and its recording dot blinks for 2.25 s at most.
			static const pbd_ui::fonts type = pbd_ui::preload_fonts();
			const auto legend = pbd::clips::hud::legend_for(pbd::clips::hud::load(), pbd::controllers::read_display());
			pbd_ui::layer out;
			out.fit_across(pbd::overlay_canvas::toast_line);
			pbd_ui::clip_toast(out, pbd_ui::atlas_ref::pick(m_output_scale * pbd_ui::fitted_scale(), pbd_xbox_glyphs()), type, toast, legend, at);
			out.flush(m_compiled);
		}

		compiled_resource pbd_clip_overlay::get_compiled()
		{
			if (!visible || Emu.IsStopped())
				return {};
			return m_compiled;
		}
	} // namespace overlays
} // namespace rsx
