#include "stdafx.h"
#include "Emu/PBD/emulator/display/pbd_overlay_controls.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/match/pbd_notice_art.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"
#include "Emu/PBD/core/match/pbd_set_waiting_commands.h"
#include "Emu/PBD/core/practice/pbd_practice_match_prompt.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

namespace pbd::session_runtime
{
	bool overlay_controls::match_prompt(const pbd::game_overlay::snapshot& panel)
	{
		return pbd::practice::match_prompt::interrupts(panel, practice.enabled, static_cast<bool>(match.peer.enabled));
	}

	void overlay_controls::poll_command()
	{
		const auto now = session_clock::now();
		if (now < engine.game_overlay.next_poll)
			return;
		// Poll inside one 60 Hz input frame so opening or replacing a panel cannot expose a stale press to the guest.
		engine.game_overlay.next_poll = now + std::chrono::milliseconds(8);
		if (lobby.poll_command())
			confirmed.publish_through(engine.next_index);
		if (const auto refused = pbd::notice_art::poll_search(engine.game_overlay.search, std::chrono::steady_clock::now()); !refused.empty())
			pbd_session_log.error("Search badge file refused: %s.", refused);
		// Windows refuses the launcher's rename over menu.pbd while it is open here, so avoid opening it every poll.
		// Recheck even an equal stamp after a few frames: two replacements can share one filesystem time.
		std::error_code written_error;
		const auto written = std::filesystem::last_write_time(engine.game_overlay.command, written_error);
		if (!written_error && engine.game_overlay.stamp.unchanged(written, now))
			return;
		engine.game_overlay.stamp.valid = false;
		auto parsed = pbd::game_overlay::read(engine.game_overlay.command);
		if (!parsed.value)
		{
			// The launcher may be replacing the file at this moment.
			if (parsed.error != "unavailable" && parsed.error != "read_failed" && parsed.error != engine.game_overlay.last_error)
				pbd_session_log.error("In-game menu command refused: %s.", parsed.error);
			engine.game_overlay.last_error = parsed.error;
			return;
		}
		// The hidden selector needs the next game boundary. Leave a competing menu unread until the selector
		// releases the pad, so the latest panel (including a replacement or dismissal) wins then.
		if (parsed.value->visible && (selection_owns_input() || (practice_menu && !match_prompt(*parsed.value))))
			return;
		// Take the stamp before the read so a change while reading is visible at the next poll.
		const bool newer = parsed.value->generation > engine.game_overlay.panel.generation;
		if (!written_error)
			engine.game_overlay.stamp.remember(written, now, newer);
		engine.game_overlay.last_error.clear();
		if (!newer)
			return;
		apply_panel(std::move(*parsed.value));
	}

	void overlay_controls::apply_panel(pbd::game_overlay::snapshot&& panel)
	{
		// The notices' pictures and plates the launcher finished after this game started.
		pbd::notice_art::retry(std::chrono::steady_clock::now());
		const bool was_visible = engine.game_overlay.panel.visible;
		// A republish of the shown panel with the same rows (a countdown ticking in a row's detail) keeps the player's
		// highlight and does not take the controller again.
		const bool continuing = pbd::game_overlay::continues(engine.game_overlay.panel, panel);
		const u32 file_selected = panel.selected;
		const u32 highlight = pbd::game_overlay::republished_highlight(engine.game_overlay.panel, engine.game_overlay.file_selected, panel);
		engine.game_overlay.panel = std::move(panel);
		engine.game_overlay.panel.selected = highlight;
		engine.game_overlay.file_selected = file_selected;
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
			// Time while the panel owns the pad cannot count toward leaving Practice.
			if (practice.enabled && engine.game_overlay.panel.visible)
				leave_asked(engine.session, engine.shown_stats(), practice_leave, 0);
			engine.game_overlay.ignore_until_release = true;
			if (engine.game_overlay.panel.visible)
				engine.game_overlay.claim = true;
		}
		lobby.publish_game_overlay();
		if (const auto carried = pbd::lobby_set::menu_panel_applied(engine.game_overlay.panel, match.lobby.pending_command, match.lobby.menu_generation))
			lobby.menu_command(*carried);
		// A countdown republishes once a second; only a new panel is worth a line.
		if (!continuing)
			pbd_session_log.notice("In-game menu generation %llu: %s (%u row(s)).", static_cast<unsigned long long>(engine.game_overlay.panel.generation),
				engine.game_overlay.panel.visible ? "shown" : "hidden", engine.game_overlay.panel.row_count);
	}

	bool overlay_controls::emit(std::string_view action)
	{
		auto& overlay = engine.game_overlay;
		if (overlay.events.publish(overlay.dir, overlay.panel, action))
			return true;
		pbd_session_log.error("In-game menu could not publish its %s choice.", action);
		return false;
	}

	void overlay_controls::move(s32 direction)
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
				lobby.publish_game_overlay();
				return;
			}
		}
	}

	bool overlay_controls::selection_owns_input()
	{
		return match.lobby.selection && match.lobby.selection->hidden();
	}

	void overlay_controls::read_pad()
	{
		const bool held_practice = practice.enabled && (engine.game_overlay.panel.visible || engine.game_overlay.claim ||
			engine.game_overlay.ignore_until_release);
		if (engine.game_overlay.panel.visible && match_prompt(engine.game_overlay.panel) &&
			pbd::practice::match_prompt::expired(engine.game_overlay.panel, pbd::unix_ms()))
		{
			engine.game_overlay.panel.visible = false;
			engine.game_overlay.ignore_until_release = true;
			lobby.publish_game_overlay();
		}
		const auto [pad, settings] = pbd::settings_menu::sample_pad(pbd_local_pad_word);
		// The release is watched in the selection too: a press held from the panel into the next game's selection would
		// otherwise keep its hold through the whole selection and claim the controller again at the first battle frames.
		const auto claim = pbd::game_overlay::read_claim(engine.game_overlay.ignore_until_release, pad, engine.game_overlay.panel.visible,
			selection_owns_input(), settings);
		engine.game_overlay.ignore_until_release = claim.ignore_until_release;
		engine.game_overlay.claim = claim.claimed;
		pbd::practice::match_prompt::release_pad(held_practice, claim, []
			{
				(void)pbd_local_pad_word(pbd::input_taps::reader::practice);
			});
		engine.game_overlay.hold_buttons = pbd::game_overlay::hold_buttons(engine.game_overlay.hold_buttons, pad, claim);
		if (!claim.navigate)
		{
			engine.game_overlay.pad_prev = pad;
			return;
		}
		const u16 pressed = static_cast<u16>((pad & ~engine.game_overlay.pad_prev) |
											 (pbd::game_overlay::take_back(engine.game_overlay.panel.generation) ? pad_bits::circle : 0));
		if (match.lobby.set && match.peer.live.enabled && (pressed & (pad_bits::left | pad_bits::right)) &&
			engine.game_overlay.panel.kind == pbd::game_overlay::panel_kind::menu &&
			pbd::set_notices::look_of(engine.game_overlay.panel) == pbd::set_notices::panel_look::between)
		{
			// A locked set (Ranked) keeps its delay: Left/Right do nothing here.
			if (!match.peer.delay.choice.locked)
			{
				match.peer.delay.choice.step(match.peer.delay.input_delay, (pressed & pad_bits::right) ? 1 : -1);
				if (engine.live_stats && !match.peer.delay.opponent_delay)
					engine.live_pub.next_delay(match.peer.delay.choice.pending);
				pbd::session_runtime::publish_delay_board(match);
				lobby.publish_game_overlay();
			}
		}
		else if (pressed & pad_bits::up)
			move(-1);
		else if (pressed & pad_bits::down)
			move(1);
		else if (pressed & pad_bits::cross)
		{
			const bool enabled = !engine.game_overlay.panel.row_count || engine.game_overlay.panel.rows[engine.game_overlay.panel.selected].enabled;
			if (enabled && emit("confirm") && engine.game_overlay.panel.close_on_action)
			{
				engine.game_overlay.panel.visible = false;
				engine.game_overlay.ignore_until_release = true;
				lobby.publish_game_overlay();
			}
		}
		else if ((pressed & pad_bits::circle) && pbd::game_overlay::can_go_back(engine.game_overlay.panel))
		{
			if (emit("back") && engine.game_overlay.panel.close_on_action)
			{
				engine.game_overlay.panel.visible = false;
				engine.game_overlay.ignore_until_release = true;
				lobby.publish_game_overlay();
			}
		}
		engine.game_overlay.pad_prev = pad;
	}

	bool overlay_controls::leave_requested()
	{
		if (!engine.session.enabled)
			return false;
		// A visible panel prevents local replay and Practice controls from seeing the launcher's STOP.
		if (engine.stop_file.written())
			return true;
		if (!match.lobby.set)
			return false;
		// The chord completed on the last samples before this hold; their completed row is not reached while it holds.
		if (engine.session.pending_end == user_stopped)
			return true;
		const auto [pad, settings] = pbd::settings_menu::sample_pad(pbd_local_pad_word);
		if (leave_asked(engine.session, engine.shown_stats(), leave_chord, settings ? 0 : pad))
		{
			pbd_session_log.warning("Start + Select held for %u ms while the in-game menu held boundary %u: the player leaves the session.",
				pbd::live_stats::leave_hold_total_ms, index);
			return true;
		}
		return false;
	}
} // namespace pbd::session_runtime
