// Practice menu rows and their published state.
#include "stdafx.h"
#include "pbd_practice_menu_builder.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/core/practice/pbd_practice_takes.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"

namespace category = pbd::practice::categories;
namespace practice_rows = pbd::practice::practice_rows;
using pbd::practice::prompt_action;
using pbd::practice::training_mode;

namespace
{
	// Moves from the move list as a menu value: the move's own name for one, otherwise how many are picked from at random.
	std::string moves_label(const pbd::practice::dummy_move::runtime& moves, const std::vector<u32>& ids)
	{
		if (ids.size() != 1)
			return fmt::format("Random: %u moves", static_cast<u32>(ids.size()));
		const auto name = pbd::practice::dummy_move::picker_move_name(moves, ids[0]);
		return name ? pbd::practice::menu::shortened(std::string(*name), 26) : "1 move";
	}

	// Offense's Action After a Hit or Block as its row shows it: the input, the recorded Dummy Action, or the chosen moves (the
	// move's own name for one, otherwise how many the dummy picks from at random).
	std::string reaction_name(const pbd::practice::contact_reaction& reaction, const pbd::practice::dummy_move::runtime& moves)
	{
		using pbd::practice::after_contact;
		switch (reaction.kind)
		{
		case after_contact::none: return "None";
		case after_contact::movement: return pbd::practice::movement::reaction_input_name(reaction.input);
		case after_contact::action: return pbd::session_runtime::dummy_slot_name(reaction.slot);
		case after_contact::moves: break;
		}
		using pbd::practice::dummy_move::source;
		const auto& settings = moves.link.reactions;
		return moves_label(moves, settings.after_hit.kind == source::moves ? settings.after_hit.ids : settings.after_guard.ids);
	}
} // namespace

void pbd::session_runtime::practice_control_steps::native_menu::decision_rows()
{
	auto& bar = practice.view.menu_prompts;
	// "Record this movement?": Yes keeps the take in its slot, Record again goes back to the ready state, and Exit without
	// recording drops it. Yes and Exit return to the Defense rows of Practice Settings.
	const auto slot_name = practice.dummy.record_name();
	const auto& slot = practice.dummy.record_slot();
	const auto recording = pbd::practice::controls::playback_frames(pbd::practice::controls::take_body(slot.frames, slot.stop_chord_frames),
		slot.leading_neutral_frames, slot.trailing_neutral_frames, slot.trim_neutral);
	const std::string replaces = slot.frames.empty() ? std::string{} : fmt::format(", replacing its %.1f s recording", recording.size() / 60.0);
	practice.view.dialog_title = "Record this movement?";
	row("Yes", "", !practice.dummy.pending.words.empty(),
		fmt::format("Save this %.1f s take to %s%s.", practice.dummy.pending.words.size() / 60.0, slot_name, replaces));
	row("Record again", "", practice.native.pause_valid, "Discard this take and record a new one.");
	row("Exit without recording", "", true, fmt::format("Discard this take and keep %s as it was.", slot_name));
	panel.selected = practice.dummy.choice;
	bar.add("{cross}", "Confirm", prompt_action::confirm);
}

void pbd::session_runtime::practice_control_steps::native_menu::offense_rows()
{
	for (u32 at = practice_rows::first; at < practice_rows::restore; ++at)
		choice_row(at);
	rows[practice_rows::movement].gap = 8;
	// The row shows the reaction itself: the input, the recorded Dummy Action or the chosen moves.
	rows[practice_rows::after_contact].detail = reaction_name(practice.offense.reaction, practice.move_bank.get());
	// An unset Attack Data (0) shows as Not Set; its dropdown still opens on Type 1, the value it writes.
	auto& attack_data = rows[practice_rows::first + static_cast<u32>(pbd::practice::native::option::attack_data)];
	if (attack_data.detail == "Type 1")
	{
		const auto game = pbd::practice::native::inspect(true);
		u32 attack = umax;
		if (game.practice && read_word(game.practice + game_address::practice_option::attack_data, attack) && attack == 0)
			attack_data.detail = "Not Set";
	}
	const bool settled = dummy_settled();
	restore_row(settled && practice.menu.game_defaults.has_value(),
		!settled                    ? busy :
		practice.menu.game_defaults ? "Return the game's practice options to the values Practice started with, Movement Technique to Neutral, Action After a "
	                                  "Hit or Block to None, Count to Hits or Blocks, After to 1 Time and Input Delay Frames to Not Set." :
									  "The game's practice options can't be read right now.");
}

void pbd::session_runtime::practice_control_steps::native_menu::offense_header()
{
	// When the reaction comes, in the header's words: "after each block", "after every 3 hits".
	const auto counted_words = [&](bool plural)
	{
		using pbd::practice::contact_counted;
		return practice.offense.counted == contact_counted::blocks ? (plural ? "blocks" : "block") :
		       practice.offense.counted == contact_counted::hits   ? (plural ? "hits" : "hit") :
		                                                             (plural ? "hits or blocks" : "hit or block");
	};
	const std::string when = practice.offense.times <= 1 ? fmt::format("after each %s", counted_words(false)) :
	                                                       fmt::format("after every %u %s", practice.offense.times, counted_words(true));
	// What the dummy does now, under the list header.
	const auto reaction = reaction_name(practice.offense.reaction, practice.move_bank.get());
	if (practice.dummy.enabled && practice.offense.reaction.kind != pbd::practice::after_contact::none)
		practice.view.header = practice.offense_off ?
		                           fmt::format("Reaction off \xC2\xB7 {select}+{circle} turns %s back on in the fight", reaction) :
		                           fmt::format("%s %s \xC2\xB7 {select}+{circle} turns it off", reaction, when);
	else if (practice.dummy.enabled && !practice.movement.input_sequence.empty())
	{
		const char* name = pbd::practice::movement::preset_name(practice.offense.movement);
		practice.view.header = practice.offense_off ?
		                           fmt::format("Movement off \xC2\xB7 {select}+{circle} turns %s back on in the fight", name) :
		                           fmt::format("%s \xC2\xB7 {select}+{circle} turns it off in the fight", name);
	}
}

void pbd::session_runtime::practice_control_steps::native_menu::action_slot_rows()
{
	// Dummy Action slots: a recording, a move from the move list or Not Set, with a frequency weight changed by L1/R1.
	for (u32 i = 0; i < pbd::practice::slot_count; ++i)
	{
		const auto& slot = practice.dummy.slots[i];
		// A slot shows its recording's length or its move's name; a slot from an older save that holds several
		// moves shows how many it picks from at random.
		const bool moves = !slot.moves.empty();
		const bool filled = !slot.frames.empty() || moves;
		const std::string action = moves  ? moves_label(practice.move_bank.get(), slot.moves) :
		                           filled ? fmt::format("%.1f s", slot.play_words().size() / 60.0) :
		                                    "Not Set";
		row(dummy_slot_name(i), action, practice.native.pause_valid,
			filled ? "{l1}/{r1} sets how often the dummy picks this action; at 0 it is never picked." :
					 "Choose Recording to record an action for the dummy, or Choose from Move List.",
			!filled);
		if (filled)
			rows.back().frequency = std::clamp<u32>(slot.frequency, pbd::practice::min_frequency, pbd::practice::max_frequency);
	}
}

void pbd::session_runtime::practice_control_steps::native_menu::defense_rows()
{
	action_slot_rows();
	for (u32 at = practice_rows::first + pbd::practice::slot_count; at < practice_rows::first + pbd::practice::dummy_rows::restore; ++at)
		choice_row(at);
	restore_row(true,
		"Return the interval, movement, wavedash speed, wavedash and dash ends, trim, frequencies and input delay to their defaults; recordings are kept.");
}

void pbd::session_runtime::practice_control_steps::native_menu::defense_header()
{
	const auto& slots = practice.dummy.slots;
	const u32 recorded = static_cast<u32>(std::count_if(slots.begin(), slots.end(), [](const auto& slot)
		{
			return !slot.frames.empty() || !slot.moves.empty();
		}));
	const bool playing = practice.dummy.state == dummy_state::playing;
	std::string what;
	if (recorded && options().dummy_all_zero())
		what = "every one at Frequency 0, so none plays";
	else if (playing)
		what = "Playing";
	else if (recorded)
		what = "{select}+{circle} plays them in the fight";
	else if (options().movement_alone())
		what = "{select}+{circle} plays the movement in the fight";
	else if (!practice.movement.input_sequence.empty())
		what = fmt::format("%s plays only before a recorded action", pbd::practice::movement::preset_name(practice.defense.movement));
	practice.view.header = fmt::format("%u of 8 slots recorded", recorded) + (what.empty() ? "" : " \xC2\xB7 " + what);
}

void pbd::session_runtime::practice_control_steps::native_menu::restart_rows()
{
	const char* load_buttons = pbd::practice::controls::return_buttons(practice.button_map);
	namespace restart_rows = pbd::practice::restart_rows;
	const bool position_ready =
		situation_ready && pbd::game_lifecycle::placement_available(practice.restart.position, lifecycle_scope(), practice.restart.placement);
	row("Restart", "Unavailable", situation_ready,
		!situation_ready ? "Restart isn't available right now." :
		position_ready   ? "Restart the fight now at the Restart Position." :
						   "Remember a position first, or choose another Restart Position.");
	choice_row(restart_rows::position);
	if (situation_ready)
		rows[restart_rows::restart].detail = rows[restart_rows::position].detail;
	row("Remember this moment", situation_ready ? (remembered_ready ? "Stored" : "Not Set") : "Unavailable", situation_ready,
		!situation_ready ? "Remembering isn't available right now." :
		r3_remembers     ? fmt::format("Keep the current fight state in memory ({r3} in game). Use %s to return to it.", load_buttons) :
						   fmt::format("Keep the current fight state in memory. Use %s to return to it.", load_buttons),
		!remembered_ready);
	choice_row(restart_rows::dummy_direction);
	choice_row(restart_rows::switch_positions);
	restore_row(true,
		"Set Restart Position to Centre, Dummy Direction to Front and Switch Positions off; a remembered position is kept.");
	// In-game chords, under the list: the restarts, Remember, and the dummy chord (Defense's playback toggle, or
	// in Offense with a Movement chosen, the movement's).
	auto& legend = practice.view.list_legend;
	legend.add("{select}+{cross}", "Restart");
	legend.add(load_buttons, "Back to it");
	legend.add("{select}+{dpad:u}/{dpad:d}", "Background/Foreground Wall");
	legend.add("{select}+{dpad:l}/{dpad:r}", "Left/Right Wall");
	if (r3_remembers)
		legend.add("{r3}", "Remember");
	const bool offense = practice.training_mode == pbd::practice::training_mode::offense;
	const bool reaction = offense && practice.offense.reaction.kind != pbd::practice::after_contact::none;
	const bool movement = offense && !practice.movement.input_sequence.empty();
	legend.add("{select}+{circle}", reaction ? "Reaction On/Off" : movement ? "Movement On/Off" :
																			  "Play/Stop Dummy (Defense)");
	panel.selected = practice.menu.row;
}

void pbd::session_runtime::practice_control_steps::native_menu::display_rows()
{
	for (u32 at = 0; at < pbd::practice::display_rows::restore; ++at)
		choice_row(at);
	rows[pbd::practice::display_rows::p1_history].gap = 8;
	restore_row(true, "Set every row on this page back to Display.");
	panel.selected = practice.menu.row;
}

// The pages that act at once: leaving the fight for a selection or the move list, the in-game Settings and Exit Practice.
void pbd::session_runtime::practice_control_steps::native_menu::selection_rows()
{
	const auto gate = pbd::practice::selection_gate_for(practice.dummy.state);
	const bool open = gate != pbd::practice::selection_gate::refuse;
	panel.selected = 0;
	if (page == category::character_selection)
		row("Go to Character Selection", "", open,
			open ? pbd::practice::selection_help(true, pbd::practice::selection_names_stop(practice.training_mode, gate)) : busy);
	else if (page == category::stage_selection)
	{
		for (u32 at = 0; at < pbd::practice::stage::row_count; ++at)
			row(std::string(pbd::practice::stage::row_name(at)), "", open, open ? "Load this stage with the same fighters." : busy);
		panel.selected = practice.menu.row;
	}
	else if (page == category::move_list)
		row("Open Move List", "", practice.native.pause_valid && open,
			open ? "Open your character's command list; any dummy playback stops. Close the list to return here." : busy);
	else if (page == category::settings)
		// The in-game Settings menu (also Esc) opens over this menu and returns to it when closed.
		row("Open Settings", "", true, "Change the volume, resolution, window, VSync, audio output and display (Esc in game).");
	else
		row("Exit Practice", "", true, "Leave Practice and return to the launcher (hold {start}+{select} in game).");
}

void pbd::session_runtime::practice_control_steps::native_menu::training_rows()
{
	// The Training Mode row first; the rows after it belong to the mode in view.
	choice_row(practice_rows::mode);
	if (practice.training_mode == training_mode::offense)
	{
		offense_rows();
		offense_header();
	}
	else if (practice.training_mode == training_mode::defense)
	{
		defense_rows();
		defense_header();
	}
	panel.selected = practice.menu.row;
}
