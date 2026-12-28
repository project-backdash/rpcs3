// Practice menu rows and their published state.
#include "stdafx.h"
#include "pbd_practice_menu_builder.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"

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
	const auto visible = pbd::practice::visible_menu_rows(static_cast<u32>(rows.size()), panel.selected, pbd::game_overlay::max_rows);
	practice.view.mouse_row_base = visible.first;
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
