#pragma once

#include "Emu/PBD/core/match/pbd_set_notices.h"
#include <type_traits>

namespace pbd::session_runtime
{
	template <typename KeepPeer>
	struct overlay_controls : boundary
	{
		overlay_controls(boundary call, const u32& tick, const KeepPeer& keep) : boundary(call), index(tick), keep_peer(keep) {}

		const u32& index;
		const KeepPeer& keep_peer;
		bool practice_menu = false;
		session_clock::time_point chord_from{};

		replay_control_result run()
		{
			if (!engine.game_overlay.enabled)
				return replay_control_result::go;
			practice_menu = practice.menu_claimed();

			// Also at every boundary, so the mute ends with the selection even when no local sample follows it at once.
			lobby_selection_audio();

			// A hidden selection owns this PC's input while it runs, so presses do not navigate the loading card and
			// the claim stays off.

			// Between games no sample is admitted, so a lobby set reads the leave chord and the stop file here; nothing
			// read here reaches the game.

			poll_command(false);
			if (practice_menu && !match_prompt(engine.game_overlay.panel) && !engine.game_overlay.claim && !engine.game_overlay.ignore_until_release)
				return replay_control_result::go;
			read_pad();
			bool held = false;
			for (u32 polls = 0; engine.game_overlay.panel.visible || (match.lobby.set && match.lobby.set->complete() && match.lobby.set->healthy()); polls++)
			{
				if (!engine.active.load())
					return replay_control_result::stopped;
				if (!held)
				{
					held = true;
					vm::temporary_unlock(ppu);
				}
				if (!engine.game_overlay.audio_muted)
				{
					pbd::player_volume::mute();
					engine.game_overlay.audio_muted = true;
				}
				if (polls % 20 == 0)
					rsx::set_native_ui_flip();
				if (pbd_emulation_stopping(ppu))
					return replay_control_result::stopped;
				if (!keep_peer())
					return replay_control_result::stopped;
				// The caller's own finish after a stopped result then changes nothing: the first end keeps its reason.
				if (lobby_leave_asked(polls))
				{
					finish(user_stopped);
					return replay_control_result::stopped;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
				poll_command(false);
				read_pad();
				engine.overlay_poll_ns.store(engine.now_ns() | 1);
			}
			// A hidden selection still running keeps the game muted; lobby_selection_audio restores it when the selection ends.
			if (engine.game_overlay.audio_muted && !match.lobby.selection_audio_muted)
			{
				pbd::player_volume::restore();
				engine.game_overlay.audio_muted = false;
			}
			// The panel is hidden here. The press that closed it keeps the claim until released, except while a hidden selection
			// (begun by the command that ended this hold) owns the input.
			engine.game_overlay.claim = engine.game_overlay.ignore_until_release && !selection_owns_input();
			if (!engine.active.load())
				return replay_control_result::stopped;
			return replay_control_result::go;
		}

		bool match_prompt(const pbd::game_overlay::snapshot& panel)
		{
			return pbd::practice::match_prompt::interrupts(panel, practice.rewind, static_cast<bool>(match.peer.enabled));
		}

		void poll_command(bool force)
		{
			const auto now = session_clock::now();
			if (!force && now < engine.game_overlay.next_poll)
				return;
			// Poll inside one 60 Hz input frame so opening or replacing a panel cannot expose a stale press to the guest.
			engine.game_overlay.next_poll = now + std::chrono::milliseconds(8);
			lobby_poll_command();
			if (const auto refused = pbd::search_badge::poll(engine.game_overlay.search, std::chrono::steady_clock::now()); !refused.empty())
				pbd_session_log.error("Search badge file refused: %s.", refused);
			// Windows refuses the launcher's rename over menu.pbd while it is open here, so a file whose write time has
			// not changed is not opened again.
			std::error_code written_error;
			const auto written = std::filesystem::last_write_time(engine.game_overlay.command, written_error);
			if (!written_error && engine.game_overlay.read_valid && written == engine.game_overlay.read_written)
				return;
			auto parsed = pbd::game_overlay::read(engine.game_overlay.command);
			if (!parsed.value)
			{
				if (parsed.error != "unavailable" && parsed.error != engine.game_overlay.last_error)
					pbd_session_log.error("In-game menu command refused: %s.", parsed.error);
				engine.game_overlay.last_error = parsed.error;
				return;
			}
			if (practice_menu && parsed.value->visible && !match_prompt(*parsed.value))
				return;
			// Taken before the read: a file replaced in between is newer than this stamp and is read again on the next poll.
			engine.game_overlay.read_valid = !written_error;
			engine.game_overlay.read_written = written;
			engine.game_overlay.last_error.clear();
			if (parsed.value->generation <= engine.game_overlay.panel.generation)
				return;
			apply_panel(std::move(*parsed.value));
		}

		void apply_panel(pbd::game_overlay::snapshot&& panel)
		{
			// The notices' pictures and plates the launcher finished after this game started.
			if (const auto art = pbd::notice_art::retry(std::chrono::steady_clock::now()))
				pbd_session_log.notice("Notice pictures: %u of %u read on a later look.", art->found, pbd::notice_art::picture_count);
			const bool was_visible = engine.game_overlay.panel.visible;
			// A republish of the shown panel with the same rows (a countdown ticking in a row's detail) keeps the player's
			// highlight and does not take the controller again.
			const bool continuing = pbd::game_overlay::continues(engine.game_overlay.panel, panel);
			const u32 file_selected = panel.selected;
			const u32 highlight = pbd::game_overlay::republished_highlight(engine.game_overlay.panel, engine.game_overlay.file_selected, panel);
			engine.game_overlay.panel = std::move(panel);
			engine.game_overlay.panel.selected = highlight;
			engine.game_overlay.file_selected = file_selected;
			if (engine.game_overlay.panel.visible && match.lobby.selection && match.lobby.selection->hidden())
			{
				match.lobby.set->refuse("selection_menu_conflict", "The lobby selection was interrupted by another menu.");
				finish(guard_failed);
				return;
			}
			// The parser range-checks selected= only on a shown panel (nothing can be chosen on a hidden one), so a hidden panel
			// with rows can carry any value. Bound it before it indexes the rows.
			if (engine.game_overlay.panel.row_count && (engine.game_overlay.panel.selected >= engine.game_overlay.panel.row_count ||
														   !engine.game_overlay.panel.rows[engine.game_overlay.panel.selected].enabled))
			{
				for (u32 row = 0; row < engine.game_overlay.panel.row_count; row++)
					if (engine.game_overlay.panel.rows[row].enabled)
					{
						engine.game_overlay.panel.selected = row;
						break;
					}
			}
			// A shown panel claims at once; a hidden one replacing it in a peer session keeps the hold while a button
			// is down.
			if (!continuing && pbd::game_overlay::takes_controller(was_visible, engine.game_overlay.panel.visible, match.peer.enabled))
			{
				engine.game_overlay.ignore_until_release = true;
				if (engine.game_overlay.panel.visible)
					engine.game_overlay.claim = true;
			}
			publish_game_overlay();
			if (const auto carried = pbd::lobby_set::menu_panel_applied(engine.game_overlay.panel, match.lobby.pending_command, match.lobby.menu_generation))
				lobby_menu_command(*carried);
			// A countdown republishes once a second; only a new panel is worth a line.
			if (!continuing)
				pbd_session_log.notice("In-game menu generation %llu: %s (%u row(s)).", static_cast<unsigned long long>(engine.game_overlay.panel.generation),
					engine.game_overlay.panel.visible ? "shown" : "hidden", engine.game_overlay.panel.row_count);
		}

		bool emit(std::string_view action)
		{
			for (u32 attempt = 0; attempt < 4; attempt++)
			{
				const u64 serial = ++engine.game_overlay.event_serial;
				const auto path = engine.game_overlay.dir / fmt::format("event-%u-%u.pbd", engine.game_overlay.panel.generation, serial);
				const auto text = pbd::game_overlay::event_text(engine.game_overlay.panel.generation, serial, action,
					engine.game_overlay.panel.selected);
				switch (pbd::file_host::publish_serial(path, text))
				{
				case pbd::file_host::serial_publication::published: return true;
				case pbd::file_host::serial_publication::next_serial: continue;
				case pbd::file_host::serial_publication::failed: break;
				}
				break;
			}
			pbd_session_log.error("In-game menu could not publish its %s choice.", action);
			return false;
		}

		void move(s32 direction)
		{
			const u32 count = engine.game_overlay.panel.row_count;
			if (!count)
				return;
			for (u32 n = 0, row = engine.game_overlay.panel.selected; n < count; n++)
			{
				row = static_cast<u32>((static_cast<s32>(row) + direction + static_cast<s32>(count)) % static_cast<s32>(count));
				if (engine.game_overlay.panel.rows[row].enabled)
				{
					engine.game_overlay.panel.selected = row;
					publish_game_overlay();
					return;
				}
			}
		}

		bool selection_owns_input()
		{
			return match.lobby.selection && match.lobby.selection->hidden();
		}

		void read_pad()
		{
			const u64 now_ms = static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::system_clock::now().time_since_epoch())
					.count());
			if (engine.game_overlay.panel.visible && match_prompt(engine.game_overlay.panel) &&
				pbd::practice::match_prompt::expired(engine.game_overlay.panel, now_ms))
			{
				engine.game_overlay.panel.visible = false;
				engine.game_overlay.ignore_until_release = true;
				publish_game_overlay();
			}
			const u16 pad = pbd_local_pad_word();
			// The release is watched in the selection too: a press held from the panel into the next game's selection would
			// otherwise keep its hold through the whole selection and claim the controller again at the first battle frames.
			const auto claim = pbd::game_overlay::read_claim(engine.game_overlay.ignore_until_release, pad, engine.game_overlay.panel.visible,
				selection_owns_input());
			engine.game_overlay.ignore_until_release = claim.ignore_until_release;
			engine.game_overlay.claim = claim.claimed;
			engine.game_overlay.hold_buttons = pbd::game_overlay::hold_buttons(engine.game_overlay.hold_buttons, pad, claim);
			if (!claim.navigate)
			{
				engine.game_overlay.pad_prev = pad;
				return;
			}
			const u16 pressed = static_cast<u16>((pad & ~engine.game_overlay.pad_prev) |
												 (pbd::game_overlay::take_back(engine.game_overlay.panel.generation) ? 0x0020 : 0));
			if (match.lobby.set && match.peer.live.enabled && match.peer.phase_delay && (pressed & 0xa000) &&
				engine.game_overlay.panel.kind == pbd::game_overlay::panel_kind::menu &&
				pbd::set_notices::look_of(engine.game_overlay.panel) == pbd::set_notices::panel_look::between)
			{
				// A locked set (Ranked) keeps its delay: Left/Right do nothing here.
				if (!match.peer.delay_locked)
				{
					match.peer.delay_choice.step(match.peer.input_delay, (pressed & 0x2000) ? 1 : -1);
					if (engine.live_stats && !match.peer.seat_delay)
						engine.live_pub.next_delay(match.peer.delay_choice.pending);
					pbd::session_runtime::publish_delay_board(match);
					publish_game_overlay();
				}
			}
			else if (pressed & 0x1000)
				move(-1);
			else if (pressed & 0x4000)
				move(1);
			else if (pressed & 0x0040)
			{
				const bool enabled = !engine.game_overlay.panel.row_count || engine.game_overlay.panel.rows[engine.game_overlay.panel.selected].enabled;
				if (enabled && emit("confirm") && engine.game_overlay.panel.close_on_action)
				{
					engine.game_overlay.panel.visible = false;
					engine.game_overlay.ignore_until_release = true;
					publish_game_overlay();
				}
			}
			else if (pressed & 0x0020)
			{
				if (emit("back") && engine.game_overlay.panel.close_on_action)
				{
					engine.game_overlay.panel.visible = false;
					engine.game_overlay.ignore_until_release = true;
					publish_game_overlay();
				}
			}
			engine.game_overlay.pad_prev = pad;
		}

		bool lobby_leave_asked(u32 polls)
		{
			if (!match.lobby.set || !engine.session.enabled)
				return false;
			// The chord completed on the last samples before this hold; their completed row is not reached while it holds.
			if (engine.session.pending_end == user_stopped)
				return true;
			const u16 pad = pbd_local_pad_word();
			const bool chord = (pad & (session_select_bit | session_start_bit)) == (session_select_bit | session_start_bit);
			const auto now = session_clock::now();
			if (!chord)
				chord_from = {};
			else if (chord_from == session_clock::time_point{})
				chord_from = now;
			const u32 hold_ms = chord ? static_cast<u32>(std::chrono::duration_cast<std::chrono::milliseconds>(now - chord_from).count()) : 0;
			if (engine.live_stats)
				engine.live_pub.leave((pad & session_select_bit) != 0, std::min(hold_ms, pbd::live_stats::leave_hold_total_ms));
			if (hold_ms >= pbd::live_stats::leave_hold_total_ms && engine.session.pending_end == collecting)
			{
				engine.session.pending_end = user_stopped;
				pbd_session_log.warning("Start + Select held for %u ms while the in-game menu held boundary %u: the player leaves the session.", hold_ms, index);
				return true;
			}
			return !engine.stop_file.empty() && polls % 200 == 0 && fs::is_file(engine.stop_file);
		}
	};
} // namespace pbd::session_runtime
