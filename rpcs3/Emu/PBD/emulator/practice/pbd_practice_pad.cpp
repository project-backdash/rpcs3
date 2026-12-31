// Practice's pad reading: the menu's controls, the mouse on the menu, the take's question, the dummy chords and the
// word each port gives the game.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/session/pbd_leave_request.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

namespace category = pbd::practice::categories;

void pbd::session_runtime::practice_control_steps::read_pad()
{
	update_pause_requests();
	// Read once per frame, so a tap shorter than a frame still opens, moves or records.
	const u16 host_pad = pbd_local_pad_word(pbd::input_taps::reader::practice);
	// Practice reads neutral while Settings is open. The host pad filters the closing buttons until each is up,
	// so they cannot start a menu action, a chord or a leave hold.
	const bool settings_claim = pbd::settings_menu::claimed();
	const u16 pad = run.overlay.claim || settings_claim ? 0 : host_pad;
	u16 pressed = static_cast<u16>(pad & ~practice.dummy.pad_prev);
	practice.dummy.pad = pad;
	practice.dummy.pad_prev = pad;
	// Cross pressed up to two frames before SELECT still counts as SELECT+Cross for the restart chords.
	const u16 chord_pressed = practice.chord_window.update(pad, pressed, index);
	const auto now = session_clock::now();
	const bool select = (pad & pad_bits::select) != 0, start = (pad & pad_bits::start) != 0;
	if (replays.leave_held({&pad, 1}, now))
	{
		leave();
		return;
	}
	const auto asked = read_requests(pressed, select, start);
	if (wait_practice_reset(pad, select, chord_pressed))
		return;
	// SELECT+Circle in either order, followed at every boundary so a Circle that
	// went down just before SELECT is known when SELECT arrives.
	std::size_t stop_chord_tail = 0;
	const bool stop_chord = practice.record_stop.update(pad, pressed, index, practice.dummy.pending.words.size(), stop_chord_tail) &&
	                        practice.dummy.state == dummy_state::recording;
	// While waiting to record or recording, START and SELECT+Circle act on their press for the take, ahead of the
	// released-pad wait.
	if (take().stop_recording_action(asked, stop_chord, stop_chord_tail))
		return;
	open_requested_panel(pad, asked);
	take().stop_unreadable_dummy(pad, now);
	if (release_practice_input(pad, select, chord_pressed))
		return;
	if (read_without_pause(pressed))
		return;
	if (!pad && !run.overlay.claim && !settings_claim)
		read_pointer(pressed);
	if (take().answer_take(pressed))
		return;
	if (menu_navigation(pressed, select))
		return;
	if (!run.in_match)
		return;
	record_chord(pressed, select, chord_pressed, now);
	replays.playback.replay.pad_prev = pad;
	replays.playback.replay.pad = pad;
}

// The mouse on the menu, read while no button is held. What it does there becomes a button press, so the menu acts on it as it
// acts on the pad; a page or row it names is checked against the menu the player saw.
void pbd::session_runtime::practice_control_steps::read_pointer(u16& pressed)
{
	if (!practice.native.paused || (!practice.menu.open && practice.dummy.state != dummy_state::confirm))
		return;
	const auto mouse = pbd::practice::mouse::take(
		{practice.menu.generation, cursor().pointer_context(), static_cast<u64>(Emu.GetEmulationIdentifier()), practice.menu.mouse_revision});
	if (!mouse)
		return;
	const bool accepted = !practice.native.request && pointer().act(*mouse, pressed);
	practice.dummy.log(practice_row("practice_mouse", index)
			.integer("generation", mouse->owner.generation)
			.integer("context", mouse->owner.context)
			.integer("action", static_cast<u32>(mouse->kind))
			.integer("value", mouse->value)
			.boolean("accepted", accepted)
			.line());
}

// False for an action with nothing to act on in the menu as it stands now.
bool pbd::session_runtime::menu_pointer::act(const pbd::practice::mouse::command& mouse, u16& pressed)
{
	using pbd::practice::mouse::action;
	const bool list_menu = dummy.state != dummy_state::confirm;
	const bool asking = menu.confirm != pbd::practice::confirm_kind::none;
	const bool move_list = menu.move_list.open;
	switch (mouse.kind)
	{
	case action::back:
		pressed |= pad_bits::circle;
		return true;
	case action::dismiss:
		// A click outside an open dropdown, question or move list closes it without a change, as Circle does.
		if (!list_menu || (!menu.dropdown_open && !asking && !move_list))
			return false;
		pressed |= pad_bits::circle;
		return true;
	case action::scroll:
		// A stage-list wheel chooses a stage even when the category rail still owns the pad focus.
		if (menu.page == category::stage_selection && !menu.dropdown_open && !asking)
			menu.rail_focus = false;
		pressed |= mouse.value ? pad_bits::down : pad_bits::up;
		return true;
	case action::prompt:
		return prompt(mouse, pressed, list_menu);
	default:
		break;
	}
	// The move list covers the rest of the menu.
	if (move_list)
		return false;
	switch (mouse.kind)
	{
	case action::choose_page:
		return page(mouse, list_menu);
	case action::hover_option:
	case action::choose_option:
		return option(mouse, pressed, list_menu);
	case action::frequency:
		if (!list_menu || menu.dropdown_open || !cursor.frequency_row())
			return false;
		pressed |= mouse.value ? pad_bits::r1 : pad_bits::l1;
		return true;
	default:
		return row(mouse, pressed, list_menu);
	}
}

// A rail click focuses that category and shows its list.
bool pbd::session_runtime::menu_pointer::page(const pbd::practice::mouse::command& mouse, bool list_menu)
{
	if (!list_menu || menu.dropdown_open || menu.confirm != pbd::practice::confirm_kind::none || mouse.value >= category::count)
		return false;
	menu.page = mouse.value;
	menu.row = 0;
	menu.rail_focus = true;
	calls.queue_sound(pbd::practice::native::sound::cursor);
	dummy.log(practice_row("practice_menu_open", calls.index)
			.integer("page", menu.page)
			.integer("pause", 1)
			.boolean("mouse", true)
			.line());
	return true;
}

// "Record this movement?" after a take: only its three answers act until it is answered. True while it is asked.
bool pbd::session_runtime::take_actions::answer_take(u16 pressed)
{
	if (dummy.state != dummy_state::confirm)
		return false;
	// The question is drawn only over the game's acknowledged pause; until then Confirm must not act on it unseen.
	if (!pause_menu.native.paused || pause_menu.pause.resume_settling(pause_menu.native.paused))
		return true;
	if (pressed & (pad_bits::up | pad_bits::down))
	{
		dummy.choice = pbd::practice::wrap_step(dummy.choice, pbd::practice::take_answer_count, (pressed & pad_bits::down) != 0);
		pause_menu.calls.queue_sound(pbd::practice::native::sound::cursor);
		return true;
	}
	if (!(pressed & pad_bits::cross))
		return true;
	if (dummy.choice == pbd::practice::take_keep && !dummy.pending.words.empty())
	{
		pause_menu.calls.queue_sound(pbd::practice::native::sound::confirm);
		dummy.accept(directory, index);
		show_recorded_slot();
	}
	else if (dummy.choice == pbd::practice::take_record_again)
	{
		pause_menu.calls.queue_sound(pbd::practice::native::sound::confirm);
		dummy.arm(index, chosen);
		pause_menu.resume_native();
	}
	else if (dummy.choice == pbd::practice::take_discard)
	{
		pause_menu.calls.queue_sound(pbd::practice::native::sound::cancel);
		dummy.clear_pending();
		dummy.log(practice_row("dummy_record_discard", index)
				.integer("slot", dummy.log_slot())
				.line());
		show_recorded_slot();
	}
	return true;
}

// Back from the take's question to the row of its slot in Defense.
void pbd::session_runtime::take_actions::show_recorded_slot()
{
	dummy.state = dummy_state::idle;
	if (training_mode != pbd::practice::training_mode::defense)
	{
		training_mode = pbd::practice::training_mode::defense;
		options.movement_refresh();
	}
	pause_menu.menu.open = true;
	pause_menu.menu.page = category::practice_settings;
	pause_menu.menu.row = dummy.record_row();
	pause_menu.menu.rail_focus = false;
	pause_menu.menu.dropdown_open = false;
	dummy.ignore_until_release = true;
	pause_menu.pause.requested = false;
}

// The open menu's controls: whatever stands on top takes them, from the move list down to the list of rows. True while the
// menu is open.
bool pbd::session_runtime::practice_control_steps::menu_navigation(u16 pressed, bool select)
{
	if (!practice.menu.open)
		return false;
	const bool asking = practice.menu.confirm != pbd::practice::confirm_kind::none;
	if (pbd::settings_menu::take_practice_resume() && practice.menu.by_escape && !asking && !practice.menu.dropdown_open)
	{
		pause_menu().resume_native();
		return true;
	}
	// Like the take's question, the menu acts only while it is drawn: a game running under it is paused again first.
	// Let the queued choice run before another press can replace it or its restore state.
	if (!practice.native.paused || practice.native.request)
		return true;
	if (practice.menu.move_list.open)
		move_list().input(pressed, select);
	else if (asking)
		navigate_question(pressed);
	else if (practice.menu.dropdown_open)
		navigate_dropdown(pressed);
	else if (!select && (pressed & pad_bits::start))
	{
		calls().queue_sound(pbd::practice::native::sound::cancel);
		pause_menu().resume_native();
	}
	else if (practice.menu.rail_focus)
		navigate_categories(pressed);
	else
		navigate_rows(pressed);
	return true;
}

// A question over the list: Up/Down move between Yes and No, Cross answers, Circle closes it as No.
// START, L1/R1 and Left wait until it closes.
void pbd::session_runtime::practice_control_steps::navigate_question(u16 pressed)
{
	if (pressed & (pad_bits::up | pad_bits::down))
	{
		practice.menu.confirm_choice = pbd::practice::wrap_step(practice.menu.confirm_choice, pbd::practice::answer_count, (pressed & pad_bits::down) != 0);
		calls().queue_sound(pbd::practice::native::sound::cursor);
	}
	else if (pressed & pad_bits::cross)
		answer_confirm(practice.menu.confirm_choice == pbd::practice::answer_yes);
	else if (pressed & pad_bits::circle)
		answer_confirm(false);
}

// The list of rows: L1/R1 only set a filled slot's frequency; Circle or Left go back to the category rail.
void pbd::session_runtime::practice_control_steps::navigate_rows(u16 pressed)
{
	if (pressed & (pad_bits::l1 | pad_bits::r1))
	{
		if (!cursor().frequency_row())
			return;
		calls().queue_sound(pbd::practice::native::sound::cursor);
		const u32 slot_index = *cursor().focused_slot();
		auto& slot = practice.dummy.slots[slot_index];
		slot.frequency = pbd::practice::step_frequency(slot.frequency, (pressed & pad_bits::r1) != 0);
		practice.dummy.log(practice_row("dummy_frequency", index)
				.integer("slot", slot_index + 1)
				.integer("weight", slot.frequency)
				.line());
	}
	else if (pbd::practice::list_back(pressed))
	{
		calls().queue_sound(pbd::practice::native::sound::cancel);
		practice.menu.rail_focus = true;
	}
	else if (pressed & (pad_bits::up | pad_bits::down))
	{
		calls().queue_sound(pbd::practice::native::sound::cursor);
		practice.menu.row = cursor().row_step((pressed & pad_bits::down) != 0);
	}
	else if (pressed & pad_bits::cross)
		activate_practice_row();
}

void pbd::session_runtime::practice_control_steps::record_chord(u16 pressed, bool select, u16 chord_pressed,
	session_clock::time_point now)
{
	// SELECT+Circle starts a take, toggles Defense playback, or toggles Offense's movement.
	if (select && (pressed & pad_bits::circle))
		select_circle_chord(now);
	else if (can_change_situation() && !run.ignore_pad_until_release)
	{
		if (select && (chord_pressed & pbd::practice::controls::restart_buttons))
			restart_chord(chord_pressed);
		else if (!select && (pressed & pad_bits::l3) && pbd::practice::controls::l3_loads(practice.button_map))
		{
			queue_reset(pbd::game_lifecycle::placement::remembered, practice.restart.variant);
			run.ignore_pad_until_release = true;
		}
		// R3 remembers unless it has an action: then the press is that action, for the fight.
		else if ((pressed & pad_bits::r3) && pbd::practice::controls::r3_remembers(practice.button_map))
		{
			if (pbd::game_lifecycle::requested())
				remember_position();
			else
				practice.view.show_notice_until("Remember Position isn't available", now + std::chrono::seconds(3));
			run.ignore_pad_until_release = true;
		}
	}
}

auto pbd::session_runtime::practice_state::filter_port(const port_read& input, pbd::throw_break::port_record& before_delay) -> port_result
{
	const u32 port = input.port;
	// Usually each port has its own controller's word. While a take is recorded P2 has the player's controller and P1 gets up by
	// itself; playback gives P2 the dummy's word and leaves P1 to the player.
	u32 raw = uses_generated_word(port) ? input.generated : input.device;
	if (port == 0)
	{
		// SELECT is a modifier: a fresh host read joins the game's device read and the boundary sample, and SELECT in
		// any of them withholds the word.
		const u16 host_now = input.read_host();
		const u16 host_held = static_cast<u16>(dummy.pad | host_now);
		const bool select_down = ((host_held | raw) & pad_bits::select) != 0;
		raw = select_modifier.filter(static_cast<u16>(raw), select_down, host_held);
		if (dummy.enabled && (dummy.mask_ui || dummy.ignore_until_release))
			raw = 0;
	}

	// An unread pause inside a fight must not let the new attack bypass the older queued word.
	const bool playing = input.in_match && (!native.pause_valid || !native.paused);
	if (port == 0 && playing)
		raw = pbd::practice::controls::map_attacks(static_cast<u16>(raw), button_map);
	// R3 itself never reaches the game: it is Remember (read from the controller itself), or, given an action, that action's
	// attacks in the fight, which map_attacks has put in its place.
	if (port == 0)
		raw &= ~u32{pad_bits::r3};
	if (pbd::practice::controls::claims_input(pause_scene(input.in_match)) || dummy.ignore_until_release ||
		input.ignore_takeover || reset_pending())
		raw = 0;
	// The in-game Settings menu holds this PC's controller from the game while it is open and until its buttons are
	// released, before Practice's own pause has landed too; the dummy's playback keeps feeding P2.
	if (pbd::settings_menu::blanks_port(pbd::settings_menu::claimed(), enabled, port, dummy.state == dummy_state::playing))
		raw = 0;
	// Input Delay Frames: P1's fight words run late; the START Practice injects below never waits. The throw break rule
	// reads ahead from the word as it was before the delay, and how long it waits.
	if (port == 0)
	{
		const bool recording = dummy.enabled &&
		                       (dummy.state == dummy_state::recording || dummy.state == dummy_state::ready);
		// P1's automated recording get-up is not a player's delayed word; it must not remain queued when control returns.
		const bool fight = playing && native.screen == screen_none && !recording;
		before_delay.practice_word = static_cast<u16>(raw);
		before_delay.practice_delay = static_cast<u8>(fight ? std::min(input_delay_frames, pbd::practice::max_input_delay) : 0);
		raw = input_delay.frame(static_cast<u16>(raw), input_delay_frames, fight);
	}
	const bool pausing = pause.requested;
	if (pausing)
		raw = 0;
	const bool practice_press = port == 0 && native.pause_valid && press_start(input.index);
	if (practice_press)
		raw = pad_bits::start;
	// A word that replaces the delayed word replaces the word before the delay too.
	if (port == 0 && (pausing || practice_press))
		before_delay.practice_word = static_cast<u16>(raw);
	return {raw, practice_press};
}

// Whether P1 presses START in this frame for Practice, to pause the game or to resume it.
bool pbd::session_runtime::practice_state::press_start(u32 index)
{
	bool pressed = false;
	// Held back while a resume settles: back-to-back STARTs read as one press.
	if (pause.requested && !pause.injected && !resume_settling())
	{
		pressed = true;
		pause.injected = true;
		pause.injected_at = index;
	}
	if (pause.resume_native && !pause.resume_injected && sounds.empty() && !native.request)
	{
		pressed = true;
		pause.resume_injected = true;
		pause.resume_native = false;
		pause.resume_watch.sent(index);
	}
	return pressed;
}

// Held Practice menus and release waits leave selection input neutral.
u16 pbd::session_runtime::practice_state::select_word(u16 raw, bool ignore_takeover) const noexcept
{
	const bool held = menu.open || dummy.state == dummy_state::confirm || dummy.ignore_until_release || ignore_takeover || reset_pending();
	return held ? u16{0} : raw;
}
