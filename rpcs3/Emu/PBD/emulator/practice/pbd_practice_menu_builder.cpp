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

namespace pbd::session_runtime
{
	namespace
	{
		// The move list as it is drawn over the menu.
		struct move_list_picture
		{
			const pbd::practice::move_list_view::state& list;
			const practice_dummy& dummy;
			practice_view& view;

			pbd::practice::move_list_line line(u32 at) const;
			std::string help() const;
			void draw(bool decision);
		};
	} // namespace
} // namespace pbd::session_runtime

void pbd::session_runtime::practice_control_steps::native_menu::row(std::string label, std::string value, bool enabled, std::string help, bool is_default)
{
	pbd::game_overlay::row next;
	next.enabled = enabled;
	next.label = std::move(label);
	next.detail = std::move(value);
	next.help = std::move(help);
	next.is_default = is_default;
	rows.push_back(std::move(next));
}

// The row at `at` of the category in view, as its line in the page's table describes it.
void pbd::session_runtime::practice_control_steps::native_menu::choice_row(u32 at)
{
	const auto line = row_line(at);
	if (!line)
		return;
	const auto list = line->choices();
	const auto waits = line->waits ? line->waits() : std::string();
	const bool known = list.current < list.options.size();
	row(line->label, known ? list.options[list.current].text : std::string("Unavailable"), known && waits.empty(),
		waits.empty() ? line->help : waits, known && list.options[list.current].is_default);
}

void pbd::session_runtime::practice_control_steps::native_menu::restore_row(bool enabled, std::string help)
{
	row("Restore Defaults", "", enabled, std::move(help));
}

void pbd::session_runtime::practice_control_steps::native_menu::begin()
{
	// Restore Defaults needs the game's starting options; the first menu opens before any can be changed here.
	if (!practice.menu.game_defaults)
		practice.menu.game_defaults = game_values();
	panel.generation = practice.menu.generation;
	panel.visible = true;
	panel.close_on_action = false;
	panel.practice = true;
	panel.title = "PRACTICE";
	panel.subtitle = "Practice";
	panel.confirm = "Choose / change";
	panel.back = "Resume";
}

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
		const auto& settings = moves.reactions;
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
	legend.add("{select}+{cross}", "Centre Restart");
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

// A question over the list: Up/Down pick Yes or No, Cross answers and Circle closes it unanswered.
void pbd::session_runtime::practice_control_steps::native_menu::confirm_dialog()
{
	const auto text = pbd::practice::confirm_message(practice.menu.confirm, page, practice.training_mode,
		pbd::practice::selection_names_stop(practice.training_mode, pbd::practice::selection_gate_for(practice.dummy.state)));
	auto& dialog = practice.view.confirm;
	dialog.open = true;
	dialog.message = text.message;
	dialog.detail = text.detail;
	dialog.focus = std::min<u32>(practice.menu.confirm_choice, pbd::practice::answer_count - 1);
	auto& bar = practice.view.menu_prompts;
	bar.add("{cross}", "Confirm", prompt_action::confirm);
	bar.add("{circle}", "Back", prompt_action::back);
	bar.add("{dpad:ud}", "Move");
}

// The name being typed for a recording set, and the set it replaces when saving asks about it.
void pbd::session_runtime::practice_control_steps::native_menu::set_name_editor()
{
	const auto* memory = practice_memory;
	if (!memory || !memory->set_editor)
		return;
	const auto& editor = *memory->set_editor;
	practice.view.header = "Recording set name: " + editor.text + "_";
	if (asking && practice.menu.confirm == pbd::practice::confirm_kind::save_recordings)
		practice.view.confirm.detail = "Saved set: " + pbd::practice::menu::shortened(
														   practice_store::set_name(memory->sets.find(editor.character, editor.position), editor.position), 24);
}

// The part of a dropdown that fits its box, with its own control bar: only the options move, and L1/R1 and START wait until
// it closes.
void pbd::session_runtime::practice_control_steps::native_menu::open_dropdown(const choice_list& list)
{
	auto& dropdown = practice.view.menu_dropdown;
	dropdown.open = true;
	dropdown.count = static_cast<u32>(std::min(list.options.size(), pbd::practice::max_options));
	dropdown.current = std::min(list.current, dropdown.count - 1);
	dropdown.focus = std::min(practice.menu.dropdown_focus, dropdown.count - 1);
	for (u32 i = 0; i < dropdown.count; ++i)
		dropdown.options[i] = list.options[i];
	auto& bar = practice.view.menu_prompts;
	bar.add("{cross}", "Confirm", prompt_action::confirm);
	bar.add("{circle}", "Cancel", prompt_action::back);
	bar.add("{dpad:ud}", "Move");
}

// The control bar while the focus is on the categories or on a row of the list.
void pbd::session_runtime::practice_control_steps::native_menu::list_prompts()
{
	auto& bar = practice.view.menu_prompts;
	if (practice.menu.rail_focus)
	{
		// Up/Down pick a category, Right or Cross move into its list.
		bar.add("{cross}", "Confirm", prompt_action::confirm);
		bar.add("{circle}/{start}", "Resume", prompt_action::resume);
		bar.add("{dpad:udr}", "Move");
		return;
	}
	if (rows[panel.selected].enabled)
		bar.add("{cross}", "Confirm", prompt_action::confirm);
	// Circle or Left go back to the categories.
	bar.add("{circle}", "Back", prompt_action::back);
	bar.add("{start}", "Resume", prompt_action::resume);
	if (cursor().frequency_row())
		bar.add("{l1}/{r1}", "Frequency", prompt_action::frequency);
	bar.add("{dpad:udl}", "Move");
}

// The rows that fit the panel. A longer page keeps its selected row visible; a row under the pointer keeps its place in the
// whole page.
void pbd::session_runtime::practice_control_steps::native_menu::visible_rows()
{
	const auto visible = pbd::practice::visible_menu_rows(static_cast<u32>(rows.size()), panel.selected, pbd::game_overlay::max_rows,
		practice.menu.first_row);
	// The renderer can read these two snapshots on opposite sides of publication. A shifted window needs a new pair.
	if (practice.view.mouse_row_base != visible.first)
		panel.generation = practice.view.menu_generation = ++practice.menu.generation;
	practice.menu.first_row = practice.view.mouse_row_base = visible.first;
	panel.row_count = visible.count;
	panel.selected = visible.selected;
	practice.view.menu_dropdown.row = panel.selected;
	for (u32 i = 0; i < panel.row_count; ++i)
		panel.rows[i] = std::move(rows[visible.first + i]);
}

// A line of the move list. In a slot's list, a move other slots already play says so: "In slots 2, 5: ".
pbd::practice::move_list_line pbd::session_runtime::move_list_picture::line(u32 at) const
{
	const auto& each = list.rows[at];
	std::string used;
	u32 uses = 0;
	if (!each.header && list.single_choice())
		for (u32 slot = 0; slot < dummy.slots.size(); ++slot)
		{
			const auto& moves = dummy.slots[slot].moves;
			if (slot != list.target && std::find(moves.begin(), moves.end(), each.id) != moves.end())
				used += (uses++ ? ", " : "") + std::to_string(slot + 1);
		}
	std::string name = uses ? std::string(uses == 1 ? "In slot " : "In slots ") + used + ": " + each.name : each.name;
	return {std::move(name), each.command, each.header, each.selectable, !each.header && list.on(each.id), at == list.focus, each.glyphs};
}

// What Cross does to the highlighted move and what Circle keeps.
std::string pbd::session_runtime::move_list_picture::help() const
{
	if (!list.focusable(list.focus))
		return {};
	const auto& focused = list.rows[list.focus];
	if (!focused.selectable)
		return "The dummy can't do this move from where it stands, so it can't be chosen.";
	if (list.on(focused.id))
		return list.single_choice() ? "{cross} turns it off. {circle} keeps this move." : "{cross} turns it off. {circle} keeps the moves that are on.";
	return list.single_choice() ? "{cross} chooses this move, replacing the slot's previous move. {circle} keeps it." :
	                              "{cross} turns it on. With several on, the dummy picks one at random each time.";
}

// The move list over the menu: the rows in view, the highlighted move's help and the list's own control bar.
void pbd::session_runtime::move_list_picture::draw(bool decision)
{
	auto& shown = view.move_list;
	shown = {};
	if (!list.open || decision)
		return;
	shown.open = true;
	shown.title = list.target == pbd::practice::move_list_view::offense_target ? std::string("Action After a Hit or Block") : dummy_slot_name(list.target);
	shown.detail = list.chosen.empty()     ? std::string("No moves on") :
	               list.chosen.size() == 1 ? std::string("1 move on") :
	                                         fmt::format("%u moves on \xC2\xB7 one at random", static_cast<u32>(list.chosen.size()));
	// Which move of how many is highlighted; the category titles are not counted.
	u32 position = 0, total = 0;
	for (u32 at = 0; at < list.rows.size(); ++at)
		if (!list.rows[at].header)
		{
			++total;
			if (at <= list.focus)
				position = total;
		}
	shown.position = fmt::format("%u / %u", position, total);
	for (u32 at = list.first; at < list.rows.size() && shown.count < shown.lines.size(); ++at)
		shown.lines[shown.count++] = line(at);
	shown.more_above = list.first > 0;
	shown.more_below = list.first + shown.count < list.rows.size();
	shown.help = help();
	auto& bar = view.menu_prompts;
	bar = {};
	bar.add("{cross}", "On/Off", prompt_action::confirm);
	bar.add("{circle}", "Done", prompt_action::back);
	bar.add("{dpad:ud}", "Move");
	bar.add("{dpad:l}/{dpad:r}", "Page");
	bar.add("{l1}/{r1}", "Category");
}

void pbd::session_runtime::practice_control_steps::native_menu::move_list()
{
	move_list_picture{practice.menu.move_list, practice.dummy, practice.view}.draw(decision);
}

void pbd::session_runtime::practice_control_steps::native_menu::build()
{
	begin();
	if (decision)
		decision_rows();
	else if (page == category::practice_settings)
		training_rows();
	else if (page == category::restart_settings)
		restart_rows();
	else if (page == category::display_settings)
		display_rows();
	else
		selection_rows();
	if (practice.dummy.state == dummy_state::recording && practice.view.header.empty())
		practice.view.header = fmt::format("Recording %s \xC2\xB7 %.1f s", practice.dummy.record_name(), timer_frames / 60.0);
	// Menu toasts replace the header text while they last.
	if (!practice.view.toast.empty())
		practice.view.header = practice.view.toast;
	asking = !decision && practice.menu.confirm != pbd::practice::confirm_kind::none;
	if (asking)
		confirm_dialog();
	set_name_editor();
	panel.selected = std::min(panel.selected, static_cast<u32>(rows.size() - 1));
	if (!decision && !asking)
	{
		const auto list = practice.menu.dropdown_open ? row_choices(practice.menu.row) : choice_list{};
		if (!list.options.empty())
			open_dropdown(list);
		else
			list_prompts();
	}
	visible_rows();
	move_list();
	pbd::game_overlay::publish(panel);
}

void pbd::session_runtime::practice_control_steps::publish_native_menu(bool decision, bool remembered_ready, bool situation_ready, u32 timer_frames)
{
	const bool r3_remembers = pbd::practice::controls::r3_remembers(practice.button_map);
	if (practice.view.native_menu)
	{
		native_menu menu{*this, decision, remembered_ready, situation_ready, timer_frames, r3_remembers};
		menu.build();
	}
}
