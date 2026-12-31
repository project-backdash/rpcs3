#include "stdafx.h"
#include "pbd_overlays.h"
#include "pbd_overlay_drawing.h"
#include "pbd_notice_drawing.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_presentation.h"
#include "Emu/PBD/core/peer/pbd_set_delay.h"
#include "Emu/PBD/core/display/pbd_live_stats_state.h"
#include "Emu/System.h"

#include <algorithm>
#include <cmath>
#include <string>

// The status line: in a session the connection when it matters and the leave chord, bottom centre, and Practice's hold countdown
// at the bottom right. A replay viewer draws its own HUD (pbd_replay_overlay.cpp).

namespace rsx
{
	namespace overlays
	{
		void pbd_net_overlay::init()
		{
			// The shared PROJECT BACKDASH fonts (PBDDisplay.otf, Barlow) and glyph atlas, packed here rather than on the present
			// thread's first frame.
			pbd_ui::preload_fonts();
			pbd_ui::notices::type();
			pbd_ui::assets::get();
			m_compiled.clear();
			m_next_refresh_us = 0;
			visible = false;
		}

		using namespace pbd_ui;

		// The leave chord's words while it is held: a Ranked set says the hold forfeits it, Set complete and every other session
		// that it leaves; "Leaving" once the hold is complete.
		std::string pbd_leave_words(const pbd::live_stats::snapshot& snap)
		{
			auto set = pbd::set_notices::load();
			// A replay keeps its set's mode for the plates, but leaving it forfeits nothing.
			const bool playing = set.active && set.generation == static_cast<u64>(Emu.GetEmulationIdentifier()) &&
			                     !pbd::replay_viewer::presentation.enabled.load(std::memory_order_relaxed);
			const auto mode = playing ? set.mode : pbd::set_notices::set_mode::lobby;
			const auto panel = pbd::game_overlay::load();
			const bool set_complete = panel.visible && panel.kind == pbd::game_overlay::panel_kind::post_set;
			const auto words = pbd::set_notices::leave_words(mode, set_complete, snap.leave_hold_ms >= pbd::live_stats::leave_hold_total_ms);
			// The delay shortcut is named where it works: not in a locked set (Ranked), and in friend rooms with per-seat delay.
			const auto delay = pbd::set_delay::load();
			if (!delay.available || delay.locked || panel.visible || snap.leave_hold_ms)
				return words;
			return words + "   {select}+{triangle}  Delay";
		}

		void pbd_leave_progress(layer& out, const pbd::live_stats::snapshot& snap, f32 left, f32 width, f32 centre)
		{
			if (!snap.leave_hold_ms)
				return;
			const f32 hold = std::min(1.f, static_cast<f32>(snap.leave_hold_ms) / pbd::live_stats::leave_hold_total_ms);
			out.rect(layer::b_lines, rgb(0xE9EEED, .16f), left, centre + 11.f, width, 2.f);
			out.rect(layer::b_lines, crimson, left, centre + 11.f, width * hold, 2.f);
		}

		struct status_drawing
		{
			const pbd::live_stats::snapshot& snap;
			const fonts& type;
			atlas_ref atlas;

			// The enabled connection line during a round: signal bars, round trip, delay and recent rollback depth. In a lobby set it
			// shows only while a round is fought (the round call and the fight), never over the intros, a knockout or the
			// held frame between games; and never under a launcher panel, which names the set's connection itself at Set
			// complete, so it is said once.
			void connection(layer& out) const
			{
				namespace at = pbd::set_notices::layout;
				if (pbd::game_overlay::load().visible)
					return;
				const auto set = pbd::set_notices::load();
				const bool current_set = set.active && set.generation == static_cast<u64>(Emu.GetEmulationIdentifier());
				const bool compact = pbd::live_stats::net_decision().compact;
				const bool second_value = snap.peer_delay || snap.next_delay;
				if (!pbd::set_notices::connection_shown(current_set, set.now, compact, second_value))
					return;
				const auto words = compact ? pbd::live_stats::delay_text(snap) : pbd::live_stats::net_text(snap);
				notices::net_line(&out, pbd::live_stats::net_bars(snap), words, 640.f, at::net_y, notices::align::centre, type.body);
			}

			// The leave chord's line in a lobby set: bottom centre, no box, the crimson line filling under it over the hold.
			void leave_centred(layer& out) const
			{
				namespace at = pbd::set_notices::layout;
				const auto words = pbd_leave_words(snap);
				const rich_style style{type.body, text_1, 16.f};
				const f32 width = rich_text(nullptr, atlas, style, 0.f, at::leave_y, words);
				const f32 left = std::round(640.f - width / 2.f);
				rich_style shadow{type.body, rgb(0x000000, .8f), 16.f};
				shadow.glyph_tint = rgb(0x000000, .6f);
				rich_text(&out, atlas, shadow, left + 1.f, at::leave_y + 1.5f, words);
				rich_text(&out, atlas, style, left, at::leave_y, words);
				pbd_leave_progress(out, snap, left, width, at::leave_y);
			}

			// Practice's hold countdown at the bottom right, no box: a soft band behind it ramps in from the left and runs off the
			// right edge. Practice keeps its own control bar on the bottom row, so it sits one row up (the HUD's empty help-line row).
			void leave_right(layer& out) const
			{
				constexpr f32 status_centre = 655.f;
				out.fit_across(pbd::overlay_canvas::foot_line);
				const auto content = pbd_leave_words(snap);
				const rich_style style{type.caption, text_1, 16.f};
				const f32 width = rich_text(nullptr, atlas, style, 0.f, status_centre, content);
				const f32 left = std::round(control_bar::right - width);
				rich_text(&out, atlas, style, left, status_centre, content);
				pbd_leave_progress(out, snap, left, width, status_centre);
				band_strip(out, layer::b_under, rgb(0x0B0304, .66f), left - 24.f - band_ramp, overlay::virtual_width + band_ramp, status_centre - 17.f, status_centre + 17.f);
			}

			void status_line(compiled_resource& compiled, bool practice_active, bool leave_line) const
			{
				layer out;
				if (practice_active)
				{
					if (leave_line)
						leave_right(out);
				}
				else if (leave_line)
					leave_centred(out);
				else
					connection(out);
				out.flush(compiled);
			}
		};

		void pbd_net_overlay::refresh_now()
		{
			const auto snap = pbd::live_stats::load();
			const bool running = snap.generation && !snap.end_reason && !Emu.IsStopped();
			// The leave prompt replaces the connection line while Select is held, in menus as well as matches.
			const bool leaving = running && snap.leave_select;
			m_leave_hold = leaving || (running && snap.leave_hold_ms);
			const bool practice = snap.mode == pbd::live_stats::mode_practice;
			const bool practice_active = practice && pbd::practice::load().active;
			// Practice lists Exit (Hold) on its own control bar, so only the hold countdown shows here.
			const bool leave_line = leaving && (!practice_active || snap.leave_hold_ms);
			const bool watching = pbd::spectator::active(static_cast<u64>(Emu.GetEmulationIdentifier()));
			// Adoption keeps the player's stats publisher alive, but the watcher's own HUD owns this generation's screen.
			const bool match_line = running && snap.in_match && !practice;
			const bool shown = !watching && (leave_line || match_line);
			visible = shown;
			m_compiled.clear();
			if (!shown)
				return;

			assets::get();
			static const fonts type = preload_fonts();
			const status_drawing draw{snap, type, atlas_ref::pick(m_output_scale, pbd_xbox_glyphs())};
			draw.status_line(m_compiled, practice_active, leave_line);
		}

		void pbd_net_overlay::update(u64 timestamp_us)
		{
			// Called by the renderer once per composited frame (withheld frames never get here); four refreshes a second outside a leave hold.
			// A replay viewer's own HUD names its state and the leave countdown in this line's place.
			if (Emu.IsStopped() || pbd::replay_viewer::presentation.enabled.load(std::memory_order_relaxed))
			{
				visible = false;
				return;
			}
			if (timestamp_us >= m_next_refresh_us)
			{
				refresh_now();
				// The leave countdown and its progress bar move continuously, so they refresh every frame.
				m_next_refresh_us = timestamp_us + (m_leave_hold ? 16000 : pbd::live_stats::refresh_interval_us);
			}
		}

		compiled_resource pbd_net_overlay::get_compiled()
		{
			if (pbd::spectator::active(static_cast<u64>(Emu.GetEmulationIdentifier())))
				return {};
			// The viewer may have started since the last update, which the renderer calls after drawing.
			if (!visible || Emu.IsStopped() || pbd::replay_viewer::presentation.enabled.load(std::memory_order_relaxed))
				return {};
			return m_compiled;
		}
	} // namespace overlays
} // namespace rsx
