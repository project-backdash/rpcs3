// Practice's pad reading: the menu's controls, the mouse on the menu, the take's question, the dummy chords and the
// word each port gives the game.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"

namespace category = pbd::practice::categories;

void pbd::session_runtime::practice_control_steps::read_pad()
{
	update_pause_requests();
	// Read once per frame, so a tap shorter than a frame still opens, moves or records.
	const u16 host_pad = pbd_local_pad_word(pbd::input_taps::reader::practice);
	// The in-game Settings menu holds this controller while it is open and until its buttons are released after it closes,
	// so Practice reads a neutral pad: no menu action, chord or leave hold, and the press that closed Settings acts on neither.
	const bool settings_claim = pbd::settings_menu::claimed();
	const u16 pad = engine.game_overlay.claim || settings_claim ? 0 : host_pad;
	u16 pressed = static_cast<u16>(pad & ~practice.dummy.pad_prev);
	trace_pad(host_pad, pad, pressed);
	practice.dummy.pad = pad;
	practice.dummy.pad_prev = pad;
	// Cross pressed up to two frames before SELECT still counts as SELECT+Cross for the restart chords.
	const u16 chord_pressed = practice.chord_window.update(pad, pressed, index);
	const auto now = session_clock::now();
	const bool select = (pad & session_select_bit) != 0, start = (pad & session_start_bit) != 0;
	if (practice_leave_held(select, start, now))
		return;
	const auto [start_press, settings_pause, settings_resume, takeover] = requested_practice_actions(pressed, select, start);
	if (wait_practice_reset(pad, select, chord_pressed))
		return;
	// SELECT+Circle in either order, followed at every boundary so a Circle that
	// went down just before SELECT is known when SELECT arrives.
	std::size_t stop_chord_tail = 0;
	const bool stop_chord = practice.record_stop.update(pad, pressed, index, practice.dummy.pending.words.size(), stop_chord_tail) &&
	                        practice.dummy.state == dummy_state::recording;
	// While waiting to record or recording, START and SELECT+Circle act on their press for the take, ahead of the
	// released-pad wait.
	if (stop_recording_action(start_press, stop_chord, takeover, stop_chord_tail))
		return;
	open_requested_panel(pad, start_press, settings_pause, takeover);
	stop_unreadable_dummy(pad, now);
	if (release_practice_input(pad, select, chord_pressed))
		return;
	if (read_without_pause(pressed))
		return;
	menu_pointer(pad, pressed, settings_claim);
	if (confirm_dialog(pressed))
		return;
	if (menu_navigation(pressed, select, settings_resume))
		return;
	if (!engine.session.in_match)
		return;
	record_chord(pressed, select, chord_pressed, now);
	playback.replay.pad_prev = pad;
	playback.replay.pad = pad;
}

void pbd::session_runtime::practice_control_steps::menu_pointer(u16 pad, u16& pressed, bool settings_claim)
{
	// Pad ownership wins while a physical control is held. Mouse actions then use the same menu
	// branches as confirm/navigation, with the renderer's page identity and absolute row checked here.
	if (!pad && !engine.game_overlay.claim && !settings_claim && practice.native.paused && (practice.menu.open || practice.dummy.state == dummy_state::confirm))
	{
		if (const auto mouse = pbd::practice::mouse::take({practice.menu.generation, pointer_context(), static_cast<u64>(Emu.GetEmulationIdentifier()), practice.menu.mouse_revision}))
		{
			bool accepted = false;
			const bool list_menu = practice.dummy.state != dummy_state::confirm;
			// Over the move list only the wheel, the control bar and a click beside it (which closes it, as Circle does) act.
			const bool move_list = practice.menu.move_list.open;
			const bool beside_list = move_list && mouse->kind != pbd::practice::mouse::action::scroll &&
			                         mouse->kind != pbd::practice::mouse::action::prompt && mouse->kind != pbd::practice::mouse::action::dismiss &&
			                         mouse->kind != pbd::practice::mouse::action::back;
			if (beside_list)
				accepted = false;
			else if (mouse->kind == pbd::practice::mouse::action::back)
			{
				pressed |= 0x0020;
				accepted = true;
			}
			else if (mouse->kind == pbd::practice::mouse::action::choose_page)
			{
				// A rail click focuses that category and shows its list.
				if (list_menu && !practice.menu.dropdown_open && practice.menu.confirm == pbd::practice::confirm_kind::none && mouse->value < category::count)
				{
					practice.menu.page = mouse->value;
					practice.menu.row = 0;
					practice.menu.rail_focus = true;
					queue_sound(pbd::practice::native::sound::cursor);
					accepted = true;
					practice_dummy_log(fmt::format("{\"type\":\"practice_menu_open\",\"boundary\":%u,\"page\":%u,\"pause\":1,\"mouse\":true}\n", index, practice.menu.page));
				}
			}
			else if (mouse->kind == pbd::practice::mouse::action::scroll)
			{
				// A stage-list wheel chooses a stage even when the category rail still owns the pad focus.
				if (practice.menu.page == category::stage_selection && !practice.menu.dropdown_open &&
					practice.menu.confirm == pbd::practice::confirm_kind::none)
					practice.menu.rail_focus = false;
				pressed |= mouse->value ? 0x4000 : 0x1000;
				accepted = true;
			}
			else if (mouse->kind == pbd::practice::mouse::action::hover_option || mouse->kind == pbd::practice::mouse::action::choose_option)
			{
				mouse_option(*mouse, pressed, list_menu, accepted);
			}
			else if (mouse->kind == pbd::practice::mouse::action::dismiss)
			{
				// A click outside an open dropdown or question closes it without a change, as Circle does.
				if (list_menu && (practice.menu.dropdown_open || practice.menu.confirm != pbd::practice::confirm_kind::none || move_list))
				{
					pressed |= 0x0020;
					accepted = true;
				}
			}
			else if (mouse->kind == pbd::practice::mouse::action::frequency)
			{
				if (list_menu && !practice.menu.dropdown_open && practice_frequency_row())
				{
					pressed |= mouse->value ? 0x0008 : 0x0004;
					accepted = true;
				}
			}
			else if (mouse->kind == pbd::practice::mouse::action::prompt)
			{
				mouse_prompt(*mouse, pressed, list_menu, accepted);
			}
			else
			{
				mouse_row(*mouse, pressed, list_menu, accepted);
			}
			practice_dummy_log(fmt::format("{\"type\":\"practice_mouse\",\"boundary\":%u,\"generation\":%u,\"context\":%u,\"action\":%u,\"value\":%u,\"accepted\":%s}\n",
				index, mouse->owner.generation, mouse->owner.context, static_cast<u32>(mouse->kind), mouse->value, json_bool(accepted)));
		}
	}
}

bool pbd::session_runtime::practice_control_steps::confirm_dialog(u16 pressed)
{
	if (practice.dummy.state == dummy_state::confirm)
	{
		// "Record this movement?": only Confirm acts.
		const auto back_to_slot = [&]()
		{
			practice.dummy.state = dummy_state::idle;
			if (practice.training_mode != pbd::practice::training_mode::defense)
			{
				practice.training_mode = pbd::practice::training_mode::defense;
				practice_movement_refresh();
			}
			practice.menu.open = true;
			practice.menu.page = category::practice_settings;
			practice.menu.row = practice_record_row();
			practice.menu.rail_focus = false;
			practice.menu.dropdown_open = false;
			practice.dummy.ignore_until_release = true;
			practice.pause.requested = false;
		};
		// The dialog is drawn only over the game's acknowledged pause; until then Confirm must not act on it unseen.
		if (!practice.native.paused || practice.resume_settling())
			return true;
		if (pressed & 0x5000)
		{
			practice.dummy.choice = pbd::practice::wrap_step(practice.dummy.choice, 3, (pressed & 0x4000) != 0);
			queue_sound(pbd::practice::native::sound::cursor);
		}
		else if (pressed & 0x0040)
		{
			if (practice.dummy.choice == 0 && !practice.dummy.pending.words.empty())
			{
				queue_sound(pbd::practice::native::sound::confirm);
				practice_dummy_accept(index, false);
				back_to_slot();
			}
			else if (practice.dummy.choice == 1)
			{
				queue_sound(pbd::practice::native::sound::confirm);
				practice_dummy_arm(index);
				resume_native();
			}
			else if (practice.dummy.choice == 2)
			{
				queue_sound(pbd::practice::native::sound::cancel);
				practice_clear_pending();
				practice_dummy_log(fmt::format("{\"type\":\"dummy_record_discard\",\"boundary\":%u,\"slot\":%u}\n", index, practice_record_log_slot()));
				back_to_slot();
			}
		}
		return true;
	}
	return false;
}

bool pbd::session_runtime::practice_control_steps::menu_navigation(u16 pressed, bool select, bool settings_resume)
{
	if (practice.menu.open)
	{
		if (settings_resume && practice.menu.by_escape && practice.menu.confirm == pbd::practice::confirm_kind::none &&
			!practice.menu.dropdown_open)
		{
			resume_native();
			return true;
		}
		// Like the dialog, the menu acts only while it is drawn: a game running under it is paused again first.
		if (!practice.native.paused)
			return true;
		// The move list, open over the menu, takes every control until Circle closes it.
		if (practice.menu.move_list.open)
		{
			practice_move_list_input(pressed, select);
			return true;
		}
		if (practice.menu.confirm != pbd::practice::confirm_kind::none)
		{
			// A question over the list: Up/Down move between Yes and No, Cross answers, Circle closes it as No.
			// START, L1/R1 and Left wait until it closes.
			if (pressed & 0x5000)
			{
				practice.menu.confirm_choice = pbd::practice::wrap_step(practice.menu.confirm_choice, pbd::practice::answer_count, (pressed & 0x4000) != 0);
				queue_sound(pbd::practice::native::sound::cursor);
			}
			else if (pressed & 0x0040)
				answer_confirm(practice.menu.confirm_choice == pbd::practice::answer_yes);
			else if (pressed & 0x0020)
				answer_confirm(false);
			return true;
		}
		if (navigate_dropdown(pressed))
			return true;
		if (!select && (pressed & session_start_bit))
		{
			queue_sound(pbd::practice::native::sound::cancel);
			resume_native();
			return true;
		}
		if (navigate_categories(pressed))
			return true;
		if (pressed & 0x000c)
		{
			// L1/R1 only set a filled slot's frequency; pages change from the rail.
			if (practice_frequency_row())
			{
				queue_sound(pbd::practice::native::sound::cursor);
				const u32 slot_index = *practice_focused_slot();
				auto& slot = practice.dummy.slots[slot_index];
				slot.frequency = pbd::practice::step_frequency(slot.frequency, (pressed & 0x0008) != 0);
				practice_dummy_log(fmt::format("{\"type\":\"dummy_frequency\",\"boundary\":%u,\"slot\":%u,\"weight\":%u}\n", index, slot_index + 1, slot.frequency));
			}
		}
		else if (pbd::practice::list_back(pressed))
		{
			// Circle or Left: back to the category rail.
			queue_sound(pbd::practice::native::sound::cancel);
			practice.menu.rail_focus = true;
		}
		else if (pressed & 0x5000)
		{
			queue_sound(pbd::practice::native::sound::cursor);
			practice.menu.row = practice_row_step((pressed & 0x4000) != 0);
		}
		else if (pressed & 0x0040)
		{
			activate_practice_row();
		}
		return true;
	}
	return false;
}

void pbd::session_runtime::practice_control_steps::record_chord(u16 pressed, bool select, u16 chord_pressed,
	session_clock::time_point now)
{
	// SELECT+Circle starts a take, toggles Defense playback, or toggles Offense's movement.
	if (select && (pressed & 0x0020))
	{
		select_circle_chord(now);
	}
	else
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		const bool test_remember = !practice.test.remembered && practice.test.remember != umax && index >= engine.session.match_start + practice.test.remember;
		const bool test_restart = !practice.test.restarted && practice.test.restart != umax && index >= engine.session.match_start + practice.test.restart;
#endif
		if (practice_can_change_situation() && !playback.takeover.ignore_pad_until_release)
		{
			if (select && (chord_pressed & 0xf440))
				restart_chord(chord_pressed);
#ifdef PBD_DIAGNOSTIC_BUILD
			else if (test_restart)
			{
				practice.test.restarted |= test_restart;
				restored = restore_takeover("practice_restart", 3, index);
				if (restored)
					practice_restart_after_restore(index);
				else
					practice.clear_rewind_observations();
				if (!restored && playback.takeover.keyframe.valid)
					engine.session.pending_end = takeover_relaunch;
			}
#endif
			else if (!select && (pressed & 0x0200) && pbd::practice::controls::l3_loads(practice.button_map))
			{
				queue_reset(pbd::game_lifecycle::placement::remembered, practice.restart.variant);
				playback.takeover.ignore_pad_until_release = true;
			}
			// R3 remembers unless it has an action: then the press is that action, for the fight.
			else if ((pressed & 0x0400) && pbd::practice::controls::r3_remembers(practice.button_map))
			{
				if (pbd::game_lifecycle::requested())
					remember_position();
				else
					practice.show_notice_until("Remember Position isn't available", now + std::chrono::seconds(3));
				playback.takeover.ignore_pad_until_release = true;
			}
#ifdef PBD_DIAGNOSTIC_BUILD
			else if (test_remember)
			{
				practice.test.remembered |= test_remember;
				request_takeover_capture(index);
				const auto event = fmt::format("{\"type\":\"practice_remember\",\"boundary\":%u,\"match\":%u,\"match_frame\":%u}\n", index, engine.session.matches, pbd::session_runtime::match_frame(engine, index));
				playback.replay.control_file.write(event.data(), event.size());
			}
#endif
		}
	}
}

auto pbd::session_runtime::practice_state::filter_port(const port_read& input, pbd::throw_break::port_record& before_delay) -> port_result
{
	const u32 port = input.port;
	u32 raw = input.device;
	bool practice_press = false;
	// In ordinary Practice both ports retain their device words. Recording gives the one live controller to P2 while
	// P1 gets up automatically; playback feeds P2 from the selected slot and leaves P1 live. Host gestures are never guest input.
	if (uses_generated_word(port))
		raw = input.generated;
	if (port == 0)
	{
		// SELECT is a modifier: a fresh host read joins the game's device read and the boundary sample, and SELECT in
		// any of them withholds the word.
		const u16 host_now = input.read_host();
		const u16 host_held = static_cast<u16>(dummy.pad | host_now);
		const bool select_down = ((host_held | raw) & session_select_bit) != 0;
		raw = select_modifier.filter(static_cast<u16>(raw), select_down, host_held);
		if (dummy.enabled && (dummy.mask_ui || dummy.ignore_until_release))
			raw = 0;
	}

	if (port == 0 && input.in_match && !native.paused)
		raw = pbd::practice::controls::map_attacks(static_cast<u16>(raw), button_map);
	// R3 itself never reaches the game: it is Remember (read from the controller itself), or, given an action, that action's
	// attacks in the fight, which map_attacks has put in its place.
	if (port == 0)
		raw &= ~u32{0x0400};
	if (pbd::practice::controls::claims_input(pause_scene(input.in_match)) || dummy.ignore_until_release ||
		input.ignore_takeover || reset_pending())
		raw = 0;
	// The in-game Settings menu holds this PC's controller from the game while it is open and until its buttons are
	// released, before Practice's own pause has landed too; the dummy's playback keeps feeding P2.
	if (pbd::settings_menu::blanks_port(pbd::settings_menu::claimed(), rewind, port, dummy.state == dummy_state::playing))
		raw = 0;
	// Input Delay Frames: P1's fight words run late; the START Practice injects below never waits. The throw break rule
	// reads ahead from the word as it was before the delay, and how long it waits.
	if (port == 0)
	{
		const bool recording = dummy.enabled &&
		                       (dummy.state == dummy_state::recording || dummy.state == dummy_state::ready);
		// P1's automated recording get-up is not a player's delayed word; it must not remain queued when control returns.
		const bool fight = input.in_match && native.screen == 0 && !native.paused && !recording;
		before_delay.practice_word = static_cast<u16>(raw);
		before_delay.practice_delay = static_cast<u8>(fight ? std::min(input_delay_frames, pbd::practice::max_input_delay) : 0);
		raw = input_delay.frame(static_cast<u16>(raw), input_delay_frames, fight);
	}
	if (pause.requested)
	{
		raw = 0;
		// Held back while a resume settles: back-to-back STARTs read as one press.
		if (port == 0 && !pause.injected && !resume_settling())
		{
			raw = session_start_bit;
			practice_press = true;
			pause.injected = true;
			pause.injected_at = input.index;
		}
	}
	if (port == 0 && pause.resume_native && !pause.resume_injected &&
		sounds.empty() && !native.request)
	{
		raw = session_start_bit;
		practice_press = true;
		pause.resume_injected = true;
		pause.resume_native = false;
		pause.resume_watch.sent(input.index);
	}
	// A word that replaces the delayed word replaces the word before the delay too.
	if (port == 0 && (pause.requested || practice_press))
		before_delay.practice_word = static_cast<u16>(raw);
	return {raw, practice_press};
}
