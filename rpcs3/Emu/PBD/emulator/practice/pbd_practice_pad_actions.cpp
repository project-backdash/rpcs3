#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "pbd_dummy_move_runtime.h"
#include "pbd_practice_paint.h"

namespace category = pbd::practice::categories;

void pbd::session_runtime::practice_control_steps::update_pause_requests()
{
	const auto current_pause = read_practice_pause();
	practice.native.pause_valid = current_pause.valid;
	practice.native.flag = current_pause.paused;
	practice.native.menu_word = current_pause.valid && current_pause.menu != 0;
	practice.native.paused = pbd::practice::controls::native_paused(current_pause.paused, practice.native.ran);
	// The game's pause acknowledgement satisfies the take's question or open menu request.
	// Clear it here because recording can resume without passing through open_panel.
	if (current_pause.valid && practice.native.paused)
	{
		practice.pause.injected_at = umax;
		if (practice.dummy.state == dummy_state::confirm || practice.menu.open)
			practice.pause.requested = false;
	}
	else if (practice.pause.requested && pbd::practice::controls::pause_press_lost(practice.pause.injected,
											 practice.pause.injected_at, index, current_pause.valid, practice.native.paused))
	{
		practice.dummy.log(practice_row("practice_pause_retry", index)
				.integer("injected_at", practice.pause.injected_at)
				.integer("state", static_cast<u32>(practice.dummy.state))
				.boolean("menu", practice.menu.open)
				.line());
		practice.pause.injected = false;
	}
	// A resume START the game has not answered is sent again while Practice still wants it, else given up so the pause is
	// taken over below. A resume not sent yet is dropped once the game runs: a START then would pause it.
	using resume_outcome = pbd::practice::controls::resume_watch::outcome;
	const bool resume_wanted = run.in_match && practice.native.screen == screen_none && !practice.menu.open &&
	                           practice.dummy.state != dummy_state::confirm && !practice.pause.requested;
	const u32 resume_sent_at = practice.pause.resume_watch.sent_at, resume_presses = practice.pause.resume_watch.presses;
	const auto resume_result = practice.pause.resume_watch.update(index, current_pause.valid, practice.native.paused, resume_wanted);
	if (resume_result == resume_outcome::resend)
	{
		practice.pause.resume_native = true;
		practice.pause.resume_injected = false;
	}
	if (resume_result == resume_outcome::resend || resume_result == resume_outcome::given_up)
		practice.dummy.log(practice_row(resume_result == resume_outcome::resend ? "practice_resume_retry" : "practice_resume_given_up", index)
				.integer("sent_at", resume_sent_at)
				.integer("presses", resume_presses)
				.integer("state", static_cast<u32>(practice.dummy.state))
				.boolean("menu", practice.menu.open)
				.boolean("requested", practice.pause.requested)
				.boolean("flag", practice.native.flag)
				.line());
	if (current_pause.valid && !practice.native.paused && practice.pause.resume_native)
		practice.pause.resume_native = false;
}

auto pbd::session_runtime::practice_control_steps::read_requests(u16 pressed, bool select, bool start) -> menu_requests
{
	menu_requests asked;
	// Updated at every boundary, before the pending Restart returns below: a START pressed while the Restart is
	// still pending, or with SELECT still down from its chord, opens the menu once the menu can take it.
	if (!select)
		practice.chord_select_held = false;
	const bool can_open = run.in_match && !practice.menu.open && practice.native.screen == screen_none &&
	                      practice.dummy.state != dummy_state::confirm;
	asked.start = practice.menu.start.update(start, (pressed & pad_bits::start) != 0, select,
		practice.restart.modifier_held && practice.chord_select_held, can_open,
		!practice.restart.reset_request && practice.native.pause_valid);
	// Esc opened Settings over the fight: pause as START does. While the pause cannot be read, or a Restart is pending, the
	// request waits; it is dropped once Settings closes, so the game never pauses after that.
	const bool can_pause = practice.native.pause_valid && !practice.restart.reset_request;
	const bool settings_shown = pbd::settings_menu::shown();
	asked.settings_opened = (can_pause || !settings_shown) && pbd::settings_menu::take_practice_pause() && settings_shown &&
	                        practice.dummy.state != dummy_state::recording &&
	                        practice.dummy.state != dummy_state::confirm &&
	                        practice.dummy.state != dummy_state::ready;
	// Discard a close with no Practice pause to answer. Otherwise leave it for the menu after the release gate.
	if (!asked.settings_opened && !practice.menu.open && !practice.pause.requested)
		pbd::settings_menu::take_practice_resume();
	// A game pause that nothing in Practice opened, shows or is leaving is answered below as a START press would
	// be: the game's pause menu is never left to the player.
	asked.game_paused = practice.pause.takeover.update(!practice.restart.reset_request &&
													   pbd::practice::controls::pause_unowned(practice.pause_scene(run.in_match)));
	if (asked.game_paused)
		practice.dummy.log(practice_row("practice_pause_takeover", index)
				.integer("state", static_cast<u32>(practice.dummy.state))
				.integer("counter", practice.boundary_counter)
				.line());
	return asked;
}

bool pbd::session_runtime::practice_control_steps::wait_practice_reset(u16 pad, bool select, u16 chord_pressed)
{
	if (!practice.restart.reset_request)
		return false;
	practice.dummy.mask_ui = true;
	if (!pad)
		practice.dummy.ignore_until_release = false;
	// Another restart chord while one is still pending replaces it: the latest choice is the one that runs.
	if (select && (chord_pressed & pbd::practice::controls::restart_buttons) && !practice.menu.open)
		restart_chord(chord_pressed);
	return true;
}

// While the dummy waits to record or records, START, SELECT+Circle and a pause of the game's own end that.
bool pbd::session_runtime::take_actions::stop_recording_action(
	const menu_requests& asked, bool stop_chord, std::size_t stop_chord_tail)
{
	const bool recording = dummy.state == dummy_state::recording;
	if ((!recording && dummy.state != dummy_state::ready) || (!asked.start && !stop_chord && !asked.game_paused))
		return false;
	if (pause_menu.menu.open || pause_menu.native.screen != screen_none || !in_match || !pause_menu.native.pause_valid)
		return false;
	if (recording)
	{
		const bool by_chord = stop_chord && !asked.start;
		const char* reason = asked.start ? "start" : by_chord ? "select_circle" :
		                                                        "native_pause";
		dummy.stop_record(index, reason, by_chord ? static_cast<u32>(stop_chord_tail) : 0u);
		return true;
	}
	dummy.state = dummy_state::idle;
	pause_menu.menu.return_slot = dummy.record_row();
	dummy.ignore_until_release = true;
	dummy.mask_ui = true;
	// START soon after Record can arrive while the game is still paused: drop the resume not yet sent so the
	// menu does not open over a game that is about to unpause.
	if (pause_menu.native.paused && !pause_menu.pause.resume_settling(pause_menu.native.paused))
	{
		pause_menu.pause.resume_native = false;
		pause_menu.open_panel();
	}
	else
	{
		pause_menu.pause.requested = true;
		pause_menu.pause.injected = false;
	}
	dummy.log(practice_row("dummy_record_cancel", index)
			.integer("slot", dummy.log_slot())
			.line());
	return true;
}

void pbd::session_runtime::practice_control_steps::open_requested_panel(u16 pad, const menu_requests& asked)
{
	// START is injected once while both physical ports are claimed. PBD becomes visible only after the game acknowledges pause.
	if (!practice.menu.open && practice.native.screen == screen_none && run.in_match && practice.native.pause_valid)
	{
		const bool paused = practice.native.paused && !practice.resume_settling();
		if (practice.pause.requested && paused && !store().holds_pause())
			pause_menu().open_panel();
		else if (asked.start || asked.settings_opened || asked.game_paused)
		{
			practice.menu.on_settings = asked.settings_opened && !asked.start;
			if (paused)
				pause_menu().open_panel();
			else
			{
				practice.pause.requested = true;
				practice.pause.injected = false;
			}
		}
	}
	if (practice.native.screen == screen_command_list && !pad && pbd::practice::paint::screen_returned())
	{
		practice.native.screen = screen_none;
		pause_menu().open_panel();
	}
	else if (practice.native.screen == screen_character_select && !run.in_match && !pad)
		practice.native.screen = screen_none;
	practice.dummy.mask_ui = practice.menu.open || practice.dummy.state == dummy_state::confirm;
}

// Without the game's pause state a take or a playback cannot go on: it stops, and what a take has so far is kept for the
// question.
void pbd::session_runtime::take_actions::stop_unreadable_dummy(u16 pad, session_clock::time_point now)
{
	const bool recording = dummy.state == dummy_state::recording;
	const bool was_recording = recording || dummy.state == dummy_state::ready;
	if (pause_menu.native.pause_valid || (!was_recording && dummy.state != dummy_state::playing))
		return;
	const bool keep_take = !dummy.pending.words.empty() && recording;
	if (was_recording)
		dummy.measure_pending();
	dummy.end_playback(keep_take ? dummy_state::confirm : dummy_state::idle);
	chosen.clear();
	pause_menu.pause.resume_native = false;
	pause_menu.pause.resume_injected = false;
	dummy.choice = pbd::practice::take_keep;
	dummy.ignore_until_release = pad != 0;
	dummy.mask_ui = pause_menu.menu.open || keep_take || dummy.ignore_until_release;
	pause_menu.view.show_notice_until(was_recording ? "Recording stopped\tThe game's practice data can't be read" :
													  "Playback stopped\tThe game's practice data can't be read",
		now + std::chrono::seconds(4));
	dummy.log(practice_row("dummy_reader_stop", index)
			.boolean("recording", was_recording)
			.integer("pending_frames", static_cast<u32>(dummy.pending.words.size()))
			.boolean("review", keep_take)
			.line());
}

bool pbd::session_runtime::practice_control_steps::release_practice_input(u16 pad, bool select, u16 chord_pressed)
{
	// Restart owns only the chord's action buttons. SELECT can stay down
	// between resets; a fresh action edge also rearms it while another is held.
	const bool restart_released = practice.restart.modifier_held && !(pad & ~pad_bits::select);
	const bool next_restart = practice.restart.modifier_held && select && (chord_pressed & pbd::practice::controls::restart_buttons) &&
	                          !practice.menu.open && practice.native.screen == screen_none &&
	                          practice.dummy.state != dummy_state::confirm &&
	                          can_change_situation();
	if (!pad || restart_released || next_restart)
	{
		run.ignore_pad_until_release = false;
		if (practice.restart.modifier_held)
			practice.dummy.ignore_until_release = false;
		if (!pad)
			practice.restart.modifier_held = false;
	}
	if (practice.dummy.ignore_until_release)
	{
		practice.dummy.mask_ui = true;
		if (!pad)
		{
			practice.dummy.ignore_until_release = false;
			pbd::practice::input_claim().store(pbd::practice::controls::claims_input(practice.pause_scene(run.in_match)) ||
												   practice.restart.reset_request.has_value(),
				std::memory_order_release);
		}
		return true;
	}
	if (practice.native.screen != screen_none)
		return true;

	return false;
}

// Without the game's pause state the menu cannot rely on the fight standing still: what is left of it is leaving, Settings
// and the answer to a take. True when that state is unreadable, whatever was pressed.
bool pbd::session_runtime::practice_control_steps::read_without_pause(u16& pressed)
{
	const u16 resume = practice.menu.open ? pad_bits::start | (practice.menu.rail_focus ? pad_bits::circle : 0) : 0;
	const bool lasts = practice.native.unread.lasts(practice.native.pause_valid, pressed, resume);
	if (practice.native.pause_valid)
		return false;
	if (!lasts)
		return true;
	if (practice.dummy.state == dummy_state::confirm)
		take().answer_take_without_pause(pressed);
	else if (practice.menu.open)
		navigate_without_pause(pressed);
	return true;
}

// Record again needs the game's pause state, so only Yes and Exit without recording remain.
void pbd::session_runtime::take_actions::answer_take_without_pause(u16 pressed)
{
	if (pressed & (pad_bits::up | pad_bits::down))
	{
		dummy.choice = dummy.choice == pbd::practice::take_keep ? pbd::practice::take_discard : pbd::practice::take_keep;
		return;
	}
	if (!(pressed & pad_bits::cross))
		return;
	if (dummy.choice == pbd::practice::take_keep && !dummy.pending.words.empty())
		dummy.accept(directory, index);
	else if (dummy.choice == pbd::practice::take_discard)
		dummy.clear_pending();
	else
		return;
	dummy.state = dummy_state::idle;
	pause_menu.close_panel();
}

// Only navigation, Settings and an explicit Exit work; open lists and questions close. A press made at a question answers it.
void pbd::session_runtime::practice_control_steps::navigate_without_pause(u16 pressed)
{
	const bool answered = practice.menu.dropdown_open || practice.menu.confirm != pbd::practice::confirm_kind::none;
	const bool leaving = practice.menu.confirm == pbd::practice::confirm_kind::exit_practice &&
	                     practice.menu.confirm_choice == pbd::practice::answer_yes && (pressed & pad_bits::cross);
	practice.menu.dropdown_open = false;
	practice.menu.confirm = pbd::practice::confirm_kind::none;
	if (practice_memory)
		practice_memory->set_editor.reset();
	if (leaving)
		leave();
	if (answered)
		return;
	if (practice.menu.rail_focus)
	{
		pbd::practice::column_focus focus{true, practice.menu.page, practice.menu.row};
		const auto step = pbd::practice::rail_step(focus, pressed, category::count, practice.menu.page != category::move_list);
		if (step != pbd::practice::rail_action::none)
		{
			practice.menu.page = focus.page;
			practice.menu.row = focus.row;
			practice.menu.rail_focus = focus.rail;
		}
	}
	else if (pbd::practice::list_back(pressed))
		practice.menu.rail_focus = true;
	else if (pressed & (pad_bits::up | pad_bits::down))
		practice.menu.row = cursor().row_step((pressed & pad_bits::down) != 0);
	else if (practice.menu.page == category::exit_practice && (pressed & pad_bits::cross))
		leave();
	else if (practice.menu.page == category::settings && (pressed & pad_bits::cross))
		pbd::settings_menu::request_open();
}

void pbd::session_runtime::practice_control_steps::select_circle_chord(session_clock::time_point now)
{
	const auto before = practice.dummy.state;
	// An Action After a Hit or Block is turned off and on the same way as a Movement Technique.
	const bool offense_reaction = practice.offense.reaction.kind != pbd::practice::after_contact::none;
	const bool offense_movement = practice.dummy.enabled && (!practice.movement.input_sequence.empty() || offense_reaction);
	switch (pbd::practice::select_circle(practice.training_mode, before, offense_movement))
	{
	case pbd::practice::circle_chord::toggle_movement:
		practice.offense_off = !practice.offense_off;
		if (practice.offense_off && practice.dummy.state == dummy_state::playing)
			practice.dummy.stop_playback(index, "chord", practice.chosen);
		practice.view.show_notice_until(fmt::format("Dummy %s %s\t{select}+{circle} turns it %s", offense_reaction ? "reaction" : "movement",
											practice.offense_off ? "off" : "on", practice.offense_off ? "back on" : "off"),
			now + std::chrono::seconds(3));
		practice.dummy.ignore_until_release = true;
		practice.dummy.log(practice_row("dummy_offense_movement", index)
				.boolean("on", !practice.offense_off)
				.integer("movement", static_cast<u32>(practice.offense.movement))
				.integer("after_contact", static_cast<u32>(practice.offense.reaction.kind))
				.line());
		break;
	case pbd::practice::circle_chord::start_recording:
		practice.dummy.start_record(index);
		// From the ready state the resume START may already be in flight; a second one would pause the game again.
		if (practice.native.paused && !practice.resume_settling())
			pause_menu().resume_native();
		break;
	case pbd::practice::circle_chord::stop_playback:
		practice.dummy.stop_playback(index, "chord", practice.chosen);
		if (practice.native.paused)
			pause_menu().resume_native();
		break;
	case pbd::practice::circle_chord::start_playback:
		if (playback().dummy_start_playback(index) && practice.native.paused)
			pause_menu().resume_native();
		practice.dummy.ignore_until_release = true;
		break;
	case pbd::practice::circle_chord::needs_defense:
		practice.view.show_notice_until("Dummy playback is in Defense\tPractice Settings > Training Mode", now + std::chrono::seconds(3));
		practice.dummy.ignore_until_release = true;
		break;
	// stop_recording_action has ended a take in progress before this chord is read.
	case pbd::practice::circle_chord::stop_recording:
	case pbd::practice::circle_chord::none:
		break;
	}
	// Like the restart chords, the toggle owns only Circle: releasing it while SELECT stays down rearms the
	// chord, so SELECT can be held and Circle tapped once to start playback and again to stop it.
	if (before == dummy_state::idle || before == dummy_state::playing)
	{
		practice.restart.modifier_held = true;
		practice.chord_select_held = true;
	}
	practice.dummy.log(practice_row("dummy_circle_chord", index)
			.integer("mode", static_cast<u32>(practice.training_mode))
			.integer("state", static_cast<u32>(practice.dummy.state))
			.line());
}
