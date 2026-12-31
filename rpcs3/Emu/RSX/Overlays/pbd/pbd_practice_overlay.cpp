#include "stdafx.h"
#include "pbd_overlays.h"
#include "pbd_overlay_drawing.h"
#include "Emu/PBD/platform/display/pbd_controller_glyphs.h"
#include "Emu/System.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <algorithm>
#include <string_view>

// Practice's HUD over the fight: the command history, Attack Info and Frame Data, toasts and the recording band.

namespace rsx
{
	namespace overlays
	{
		void pbd_practice_overlay::init()
		{
			// Pack the fixed font sizes and build the atlas now rather than on the first Practice frame.
			pbd_ui::preload_fonts();
			pbd_ui::assets::get();
			m_compiled.clear();
			visible = false;
		}

		using namespace pbd_ui;

		struct practice_hud_drawing
		{
			const pbd::practice::snapshot& snap;
			const fonts& type;
			atlas_ref atlas;
			layer out;
			// Training Overlay = Hide turns these off together; the toast and the recording band stay.
			const pbd::practice::fight_displays shown = pbd::practice::shown_displays(snap);

			void prompts()
			{
				// The session sends no control bar while Control Hints or Training Overlay is Hide; the scrim goes with it.
				if (snap.hud_visible && snap.prompts.count)
				{
					out.fit_across(pbd::overlay_canvas::foot_line);
					bar_scrim(out);
					prompt_bar(out, atlas, type.caption, control_bar::left, control_bar::centre, control_bar::right, snap.prompts.shown());
				}
			}

			void history()
			{
				if (snap.hud_visible && (shown.command_history[0] || shown.command_history[1]))
				{
					// Command history: no panel, columns at the screen edges, newest on top (shared with Replay and Analyze). Each
					// side has its own Display Settings row. Arrows are the screen directions the stick was pushed; the attack buttons
					// are the face buttons of the player's controller, for the dummy's column too.
					out.fit_across(pbd::overlay_canvas::history_line);
					const auto faces = pbd::controllers::with_display(atlas.shown, face_diamond_for);
					for (usz side = 0; side < 2; side++)
					{
						if (!shown.command_history[side])
							continue;
						const auto& history = snap.inputs[side];
						history_column(out, atlas, side, std::min<u32>(history.count, static_cast<u32>(pbd::practice::history_size)), [&](u32 row)
							{
								return history_row{history.rows[row].mask, history.rows[row].frames};
							},
							faces);
					}
				}
			}

			void panels()
			{
				if (snap.hud_visible && snap.fight_live && (shown.attack_info || shown.frame_data))
				{
					// Attack Info and Frame Data along the bottom (pbd::practice::place_panels): P1's attacks at the left, P2's at
					// the right, clear of the game's combo counter and of the command history columns, on screen for as long as
					// Display Settings has them on. A value that is not known reads "---".
					out.fit_across(pbd::overlay_canvas::readout_line);
					for (usz side = 0; side < 2; side++)
					{
						const auto& fighter = snap.fighters[side];
						const auto placed = pbd::practice::place_panels(side, shown.command_history[side], shown.attack_info, shown.frame_data, pbd::practice::panels_bottom,
							pbd::display_shape::requested());
						if (placed.attack_info)
							pbd_panel(out, type.caption, *placed.attack_info, pbd::practice::attack_info_text(fighter));
						if (placed.frame_data)
							pbd_panel(out, type.caption, *placed.frame_data, pbd::practice::frame_data_text(fighter));
					}
				}
			}

			void toast()
			{
				// A clip toast takes this slot while it shows (pbd_clip_overlay).
				if (!snap.toast.empty() && !pbd::clips::hud::toast_showing(pbd::steady_ms()))
				{
					// Toast: a short top-centre band; title, then an optional detail after a thin separator.
					out.fit_across(pbd::overlay_canvas::toast_line);
					std::string title = snap.toast, detail;
					for (auto& c : title)
						if (c == '\n')
							c = '\t';
					if (const auto tab = title.find('\t'); tab != std::string::npos)
					{
						detail = title.substr(tab + 1);
						title.resize(tab);
					}
					for (auto& c : detail)
						if (c == '\t')
							c = ' ';
					const rich_style title_style{type.caption, text_1, 16.f}, detail_style{type.body, text_2, 16.f};
					const f32 title_w = rich_text(nullptr, atlas, title_style, 0.f, 173.f, title);
					const f32 detail_w = detail.empty() ? 0.f : rich_text(nullptr, atlas, detail_style, 0.f, 173.f, detail);
					const f32 content = title_w + (detail.empty() ? 0.f : 9.f + 1.f + 9.f + detail_w);
					const auto at = centred_band(content);
					toast_frame(out, at);
					f32 x = at.text();
					x += rich_text(&out, atlas, title_style, x, 173.f, title);
					if (!detail.empty())
					{
						out.rect(layer::b_lines, separator, x + 9.f, 166.f, 1.f, 14.f);
						rich_text(&out, atlas, detail_style, x + 19.f, 173.f, detail);
					}
				}
			}

			void recording_band(u64 timestamp_us)
			{
				// Recording band, top centre: status dot, state, timer and the slot.
				// Ready to record shows the full 30 s and the control tag before the take starts; only recording blinks and drains.
				out.fit_across(pbd::overlay_canvas::band_line);
				const bool recording = snap.dummy == pbd::practice::dummy_state::recording;
				const auto state = utf8_to_u32string(recording ? "Recording" : "Ready to Record");
				const auto slot = utf8_to_u32string(snap.dummy_slot);
				constexpr u32 limit = pbd::practice::max_take_words;
				const u32 frames = std::min(snap.dummy_frames, limit);
				const auto seconds = utf8_to_u32string(std::to_string((limit - frames + 59) / 60));
				constexpr f32 gap = 10.f, timer_box = 44.f, centre = 111.f;
				const f32 content = 9.f + gap + text_width(type.caption, state) + gap + 1.f + gap + timer_box + gap + 1.f + gap +
				                    text_width(type.caption, slot);
				const auto at = centred_band(content);
				band_frame(out, at, 92.f, 130.f);
				f32 x = at.text();
				const f32 blink = recording && (timestamp_us / 500000) % 2 ? .35f : 1.f;
				out.sprite(atlas, recording ? pbd::glyphs::rec_dot : pbd::glyphs::rec_ring, x, centre - 4.5f, 9.f, rgb(0xFFFFFF, blink));
				x += 9.f + gap;
				x += out.text(type.caption, text_1, x, baseline(type.caption, centre), state) + gap;
				out.rect(layer::b_lines, separator, x, centre - 8.f, 1.f, 16.f);
				x += 1.f + gap;
				out.text(type.timer, text_1, x + (timer_box - text_width(type.timer, seconds)) / 2.f, baseline(type.timer, centre), seconds);
				x += timer_box + gap;
				out.rect(layer::b_lines, separator, x, centre - 8.f, 1.f, 16.f);
				x += 1.f + gap;
				out.text(type.caption, text_2, x, baseline(type.caption, centre), slot);
				// Progress along the band's bottom edge, between the ramps; it drains as the 30 s run out.
				out.rect(layer::b_lines, rgb(0xE9EEED, .16f), at.text(), 128.f, content, 2.f);
				out.rect(layer::b_lines, crimson, at.text(), 128.f, content * (limit - frames) / limit, 2.f);
				out.fit_across(pbd::overlay_canvas::history_line);
				pbd_ui::tag(out, type.caption, crimson, white, 1252.f, true, pbd::practice::control_tag_top(pbd::display_shape::requested()), U"You control P2");
			}

			void draw(compiled_resource& compiled, bool band, u64 timestamp_us)
			{
				prompts();
				history();
				panels();
				toast();
				if (band)
					recording_band(timestamp_us);
				out.flush(compiled);
			}
		};

		void pbd_practice_overlay::refresh_now(u64 timestamp_us)
		{
			m_snapshot = pbd::practice::load();
			// Recording and waiting to record have the top-centre band; playback runs without one.
			const bool band = m_snapshot.dummy == pbd::practice::dummy_state::recording || m_snapshot.dummy == pbd::practice::dummy_state::ready;
			const bool shown = m_snapshot.active && !Emu.IsStopped() && (m_snapshot.hud_visible || !m_snapshot.toast.empty() || band);
			visible = shown;
			m_compiled.clear();
			// The pause menu draws its own control bar and toasts; nothing of the HUD shows through it.
			if (!shown || m_snapshot.native_menu)
				return;
			assets::get();
			static const fonts type = preload_fonts();
			// One device snapshot keeps every glyph and label in this frame in the same family during a takeover.
			const auto device = pbd::controllers::read_display();
			auto atlas = atlas_ref::pick(m_output_scale * fitted_scale(), pbd_xbox_glyphs(device));
			atlas.shown = &device;
			practice_hud_drawing draw{m_snapshot, type, atlas};
			draw.draw(m_compiled, band, timestamp_us);
		}

		void pbd_practice_overlay::update(u64 timestamp_us)
		{
			if (Emu.IsStopped())
			{
				visible = false;
				return;
			}
			// Counts and the recording timer follow the newly presented simulation frame, including slow motion and Restart.
			refresh_now(timestamp_us);
		}

		compiled_resource pbd_practice_overlay::get_compiled()
		{
			if (!visible || Emu.IsStopped())
				return {};
			return m_compiled;
		}
	} // namespace overlays
} // namespace rsx
