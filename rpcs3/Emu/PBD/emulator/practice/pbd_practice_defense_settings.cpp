// Practice Settings with Training Mode on Defense: the eight Dummy Action slots, how playback runs them and what the dummy does
// between them.
#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_settings.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_takes.h"

#include <utility>

namespace dummy_rows = pbd::practice::dummy_rows;
namespace menu = pbd::practice::menu;

auto pbd::session_runtime::defense_page::find() const -> std::optional<settings_line>
{
	constexpr u32 first = pbd::practice::practice_rows::first;
	// The eight action slots share a line. The menu writes a slot's own label and help (native_menu::action_slot_rows).
	if (row - first < pbd::practice::slot_count)
		return page_line<defense_page>{row, "", "", &defense_page::action_slot_choices, &defense_page::choose_action_slot}.bind(*this);
	// Dash End takes Wavedash End's place while a dash loop is chosen.
	if (row == first + dummy_rows::movement_end && pbd::practice::end_row_for(settings.defense.movement) == pbd::practice::end_row::dash)
		return page_line<defense_page>{row, "Dash End",
			"How the dash goes into each action: straight into it, or stopping first so the action's forward or back is not read as a dash.",
			&defense_page::dash_end_choices, &defense_page::choose_dash_end}
		    .bind(*this);
	static constexpr page_line<defense_page> rows[]{
		{first + dummy_rows::interval, "Action Interval", "Time between the dummy's actions.", &defense_page::interval_choices, &defense_page::choose_interval},
		// The movements follow the dummy's side: toward and away are always relative to the player.
		{first + dummy_rows::movement, "Movement Between Actions",
			"What the dummy does whenever it is not playing or recovering from an action; with no action recorded, {select}+{circle} loops it alone (not "
			"Backdash or a sidestep).",
			&defense_page::movement_choices, &defense_page::choose_movement},
		{first + dummy_rows::wavedash_speed, "Wavedash Speed", "How many crouch dashes a second the dummy's wavedash makes.",
			&defense_page::movement_speed_choices, &defense_page::choose_movement_speed, &defense_page::movement_speed_waits},
		{first + dummy_rows::movement_end, "Wavedash End",
			"How the wavedash ends as it goes into each action: straight from the crouch dash, or with a forward or back tap.",
			&defense_page::wavedash_end_choices, &defense_page::choose_wavedash_end, &defense_page::wavedash_end_waits},
		{first + dummy_rows::trim, "Trim Neutral", "Play each recording from your first input to your last.", &defense_page::trim_choices,
			&defense_page::choose_trim},
		{first + dummy_rows::save_recordings, "Save Recordings", "Name and save the eight actions and playback settings for this dummy character.",
			&defense_page::save_set_choices, &defense_page::choose_save_set},
		{first + dummy_rows::load_recordings, "Load Recordings", "Load a named set of actions and playback settings for this dummy character.",
			&defense_page::load_set_choices, &defense_page::choose_load_set},
	};
	return find_line(*this, rows);
}

// Recording (record a take for the slot), Choose from Move List (one move from the dummy's own list) and Off. While a take is
// being recorded there are none, so Confirm acts on the row directly.
auto pbd::session_runtime::defense_page::action_slot_choices() -> choice_list
{
	choice_list out;
	if (settings.dummy.state == dummy_state::recording)
		return out;
	const auto& slot = settings.dummy.slots[row - pbd::practice::practice_rows::first];
	const bool recorded = !slot.frames.empty(), moves = !slot.moves.empty();
	if (recorded)
	{
		const double seconds = pbd::practice::controls::playback_frames(pbd::practice::controls::take_body(slot.frames, slot.stop_chord_frames),
								   slot.leading_neutral_frames, slot.trailing_neutral_frames, slot.trim_neutral)
		                           .size() /
		                       60.0;
		menu::append(out, "Recording",
			fmt::format("Control the dummy and record with {select}+{circle}; the %.1f s action stays until you keep a new one.", seconds), false,
			fmt::format("Replaces %.1f s", seconds));
	}
	else
		menu::append(out, "Recording", "Control the dummy, then {select}+{circle} records up to 30 seconds; {start} or {select}+{circle} stops.");
	const bool list = pbd::practice::dummy_move::catalog_available(settings.move_bank.get());
	menu::append(out, "Choose from Move List",
		list ? "Choose one move from the dummy's move list; the dummy does it each time this slot is picked." :
			   "The move list is available once both fighters have loaded.",
		false, moves ? move_count_text(slot.moves.size()) : std::string());
	out.options.back().enabled = list;
	menu::append(out, "Off", recorded || moves ? "Clear this slot." : "Leave this slot empty.", true);
	out.current = moves ? 1 : recorded ? 0 :
	                                     2;
	return out;
}

void pbd::session_runtime::defense_page::choose_action_slot(u32 option)
{
	const u32 slot = row - pbd::practice::practice_rows::first;
	switch (option)
	{
	case 0:
		// Record: back to the fight, ready to record this slot. SELECT+Circle starts the take and START ends it.
		if (pause_menu.native.pause_valid)
		{
			settings.dummy.slot_index = slot;
			settings.dummy.arm(settings.index, settings.chosen);
			pause_menu.resume_native();
		}
		break;
	case 1:
		// Choose from Move List: the in-game move list opens over the menu for this slot.
		move_list_menu{pause_menu.menu.move_list, settings, pause_menu.calls}.open(slot);
		break;
	default:
		if (settings.clear_action_slot(slot))
			settings.log_playback_settings(slot);
	}
}

bool pbd::session_runtime::dummy_settings::clear_action_slot(u32 at)
{
	auto& slot = dummy.slots[at];
	if (slot.frames.empty() && slot.moves.empty())
		return false;
	slot.frames.clear();
	slot.moves.clear();
	slot.move_sequence.clear();
	slot.leading_neutral_frames = 0;
	slot.trailing_neutral_frames = 0;
	slot.stop_chord_frames = 0;
	slot.side.reset();
	slot.frequency = 1;
	offense.reaction.slot_emptied(at);
	const bool playback = dummy.state == dummy_state::playing;
	// A cleared slot that is playing ends its turn; the scheduler then picks among the slots still filled, and
	// a take cut off in the middle (or in the lead-in before it) waits for the dummy to recover.
	if (playback && dummy.have_play_slot && dummy.play_slot == at)
	{
		dummy.have_play_slot = false;
		if (dummy.phase == cycle_phase::action && (dummy.play_pos || dummy.flow_given))
		{
			dummy.phase = cycle_phase::recovery;
			dummy.waited = 0;
		}
		dummy.restart_action();
	}
	// With no action left to play, playback ends now instead of finishing the gap's movement first, unless a
	// continuous movement is chosen: that then plays on alone.
	if (playback && !options.dummy_available() && !options.movement_alone())
		dummy.stop_playback(index, "slot_cleared", chosen);
	view.show_notice(dummy_slot_name(at) + " cleared", std::chrono::seconds(3));
	dummy.log(practice_row("dummy_slot_clear", index)
			.integer("slot", at + 1)
			.line());
	return true;
}

auto pbd::session_runtime::defense_page::interval_choices() -> choice_list
{
	choice_list out;
	for (u32 i = 0; i < practice_store::action_intervals.size(); ++i)
		menu::append(out, practice_store::action_intervals[i].name, practice_store::action_intervals[i].help, i == practice_store::default_interval);
	out.current = settings.interval;
	return out;
}

void pbd::session_runtime::defense_page::choose_interval(u32 option)
{
	settings.interval = option;
	settings.log_playback_settings(settings.dummy.slot_index);
}

auto pbd::session_runtime::defense_page::movement_choices() -> choice_list
{
	return menu::movement_choices(settings.defense.movement, dummy_row(), "The dummy stands still whenever it is not playing an action.");
}

void pbd::session_runtime::defense_page::choose_movement(u32 option)
{
	settings.defense.movement = static_cast<pbd::practice::movement::preset>(option);
	settings.options.movement_refresh();
	settings.dummy.log(practice_row("dummy_movement", settings.index)
			.integer("movement", option)
			.integer("tape_frames", static_cast<u32>(settings.options.movement.input_sequence.frames.size()))
			.integer("loop_start", settings.options.movement.input_sequence.loop_start)
			.line());
	// Playback of the movement alone has nothing left to do once Neutral or a one-shot is chosen.
	if (settings.dummy.state == dummy_state::playing && !settings.options.movement_alone() && !settings.options.dummy_available())
		settings.dummy.stop_playback(settings.index, "movement_neutral", settings.chosen);
}

auto pbd::session_runtime::defense_page::movement_speed_choices() -> choice_list
{
	return wavedash_speed_choices(settings.defense.wavedash_speed);
}

void pbd::session_runtime::defense_page::choose_movement_speed(u32 option)
{
	settings.defense.wavedash_speed = pbd::practice::wavedash_speed_from_option(option);
	settings.options.movement_refresh();
	settings.dummy.log(practice_row("dummy_wavedash_speed", settings.index)
			.integer("speed", settings.defense.wavedash_speed)
			.integer("tape_frames", static_cast<u32>(settings.options.movement.input_sequence.frames.size()))
			.line());
}

// Wavedash Speed only shapes a wavedash.
std::string pbd::session_runtime::defense_page::movement_speed_waits()
{
	return pbd::practice::movement::is_wavedash(settings.defense.movement) ? "" : "Choose Wavedash for Movement Between Actions first.";
}

auto pbd::session_runtime::defense_page::dash_end_choices() -> choice_list
{
	// Menu order is the dash_end order.
	using pbd::practice::movement::dash_end;
	using pbd::practice::movement::dash_end_name;
	choice_list out;
	menu::append(out, dash_end_name(dash_end::into_move),
		"The dash runs straight into the action, whose own forward or back is the next tap: record ff+2 for ff+2.", true);
	menu::append(out, dash_end_name(dash_end::stop_first),
		"The dash stops before the action, so its first forward or back is a fresh press: record f+4 for f+4.");
	out.current = static_cast<u32>(settings.defense.dash_end);
	return out;
}

void pbd::session_runtime::defense_page::choose_dash_end(u32 option)
{
	settings.defense.dash_end = static_cast<pbd::practice::movement::dash_end>(option);
	settings.dummy.log(practice_row("dummy_dash_end", settings.index)
			.integer("end", option)
			.line());
}

auto pbd::session_runtime::defense_page::wavedash_end_choices() -> choice_list
{
	// Menu order is the wavedash_end order.
	using pbd::practice::movement::wavedash_end;
	using pbd::practice::movement::wavedash_end_name;
	choice_list out;
	menu::append(out, wavedash_end_name(wavedash_end::crouch_dash),
		"The action comes straight out of the last crouch dash: record f+4 for a crouch dash f+4.", true);
	menu::append(out, wavedash_end_name(wavedash_end::forward),
		"The last crouch dash ends with forward, then the action: record f+3 for a crouch dash f,f+3.");
	menu::append(out, wavedash_end_name(wavedash_end::back),
		"The last crouch dash ends with back, then the action: record f+4 for a crouch dash b,f+4.");
	out.current = static_cast<u32>(settings.defense.wavedash_end);
	return out;
}

void pbd::session_runtime::defense_page::choose_wavedash_end(u32 option)
{
	settings.defense.wavedash_end = static_cast<pbd::practice::movement::wavedash_end>(option);
	settings.dummy.log(practice_row("dummy_wavedash_end", settings.index)
			.integer("end", option)
			.line());
}

// A dash loop has a line of its own (find); every other movement has no end to choose.
std::string pbd::session_runtime::defense_page::wavedash_end_waits()
{
	return pbd::practice::movement::is_wavedash(settings.defense.movement) ?
	           "" :
	           "Choose Wavedash, Continuous Backdash or Continuous Forward Dash for Movement Between Actions first.";
}

auto pbd::session_runtime::defense_page::trim_choices() -> choice_list
{
	choice_list out;
	menu::append(out, "On", "Each recording plays from your first input to your last.", true);
	menu::append(out, "Off", "Each recording keeps the waits before your first input and after your last.");
	out.current = settings.dummy.slots[0].trim_neutral ? 0 : 1;
	return out;
}

void pbd::session_runtime::defense_page::choose_trim(u32 option)
{
	auto& slots = settings.dummy.slots;
	const bool trim = option == 0;
	for (u32 i = 0; i < slots.size(); ++i)
		if (std::exchange(slots[i].trim_neutral, trim) != trim)
			settings.dummy.slot_changed(i);
	settings.log_playback_settings(settings.dummy.slot_index);
}

auto pbd::session_runtime::defense_page::save_set_choices() -> choice_list
{
	// While a set is being named, the open list holds the letters for its name.
	const auto* memory = pause_menu.memory;
	if (pause_menu.menu.dropdown_open && row == pause_menu.menu.row && memory && memory->set_editor && memory->dummy == memory->set_editor->character)
		return {memory->set_editor->choices(), memory->set_editor->focus};
	return store.set_choices(false);
}

void pbd::session_runtime::defense_page::choose_save_set(u32 option)
{
	store.choose_set(false, option);
}

auto pbd::session_runtime::defense_page::load_set_choices() -> choice_list
{
	return store.set_choices(true);
}

void pbd::session_runtime::defense_page::choose_load_set(u32 option)
{
	store.choose_set(true, option);
}

void pbd::session_runtime::dummy_settings::log_playback_settings(u32 slot)
{
	std::array<unsigned, pbd::practice::slot_count> weights{};
	for (u32 i = 0; i < pbd::practice::slot_count; ++i)
		if (dummy.slots[i].playable())
			weights[i] = dummy.slots[i].frequency;
	dummy.log(pbd::json::object_writer{}
			.string("type", "dummy_settings")
			.integer("slot", slot + 1)
			.integer("weight", dummy.slots[slot].frequency)
			.integer("percent", pbd::practice::controls::percentages(weights)[slot])
			.integer("interval", interval)
			.boolean("trim", dummy.slots[0].trim_neutral)
			.line());
}

void pbd::session_runtime::dummy_settings::restore_defense_defaults()
{
	interval = practice_store::default_interval;
	for (auto& slot : dummy.slots)
	{
		slot.trim_neutral = true;
		slot.frequency = 1;
	}
	defense = {};
	options.movement_refresh();
	input_delay_frames = 0;
	if (dummy.state == dummy_state::playing)
		dummy.stop_playback(index, "restore_defaults", chosen);
}
