#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "pbd_dummy_move_runtime.h"

namespace category = pbd::practice::categories;

// An option of the open question (Yes and No) or of the open dropdown.
bool pbd::session_runtime::menu_pointer::option(const pbd::practice::mouse::command& mouse, u16& pressed, bool list_menu)
{
	if (!list_menu)
		return false;
	const bool asking = menu.confirm != pbd::practice::confirm_kind::none;
	const auto highlight = [&](u32& focus)
	{
		if (focus != mouse.value)
		{
			focus = mouse.value;
			calls.queue_sound(pbd::practice::native::sound::cursor);
		}
		if (mouse.kind == pbd::practice::mouse::action::choose_option)
			pressed |= pad_bits::cross;
		return true;
	};
	if (asking && mouse.value < pbd::practice::answer_count)
		return highlight(menu.confirm_choice);
	if (menu.dropdown_open && focused && mouse.value < focused->choices().options.size())
		return highlight(menu.dropdown_focus);
	return false;
}

// A control-bar click presses that group's button only while the group is still on the bar the player sees.
bool pbd::session_runtime::menu_pointer::prompt(const pbd::practice::mouse::command& mouse, u16& pressed, bool list_menu)
{
	using pbd::practice::prompt_action;
	const auto action = static_cast<prompt_action>(mouse.value & 0xff);
	const bool second = (mouse.value & pbd::practice::prompt_second_key) != 0;
	if (!view.menu_prompts.offers(action))
		return false;
	if (action == prompt_action::confirm)
		pressed |= pad_bits::cross;
	else if (action == prompt_action::back)
		pressed |= pad_bits::circle;
	else if (action == prompt_action::resume)
		pressed |= pad_bits::start;
	else if (action == prompt_action::frequency && list_menu && !menu.dropdown_open && cursor.frequency_row())
		pressed |= second ? pad_bits::r1 : pad_bits::l1;
	else
		return false;
	return true;
}

// A row of the list, or an answer to "Record this movement?".
bool pbd::session_runtime::menu_pointer::row(const pbd::practice::mouse::command& mouse, u16& pressed, bool list_menu)
{
	const auto panel = pbd::game_overlay::load();
	const u32 base = view.mouse_row_base;
	if (!panel.visible || panel.generation != menu.generation || mouse.value < base || mouse.value - base >= panel.row_count)
		return false;
	// An open question owns the pointer; the list behind it does not answer.
	if (list_menu && menu.confirm != pbd::practice::confirm_kind::none)
		return false;
	// While the rail has focus, hovering the list leaves it alone; a click on a row moves focus into the list.
	const bool hover = mouse.kind == pbd::practice::mouse::action::hover_row;
	const bool entering = list_menu && menu.rail_focus;
	if (entering && hover)
		return false;
	if (entering)
		menu.rail_focus = false;
	u32& selected = list_menu ? menu.row : dummy.choice;
	if (selected != mouse.value || entering)
	{
		selected = mouse.value;
		calls.queue_sound(pbd::practice::native::sound::cursor);
	}
	if (hover)
		return true;
	if (!panel.rows[mouse.value - base].enabled)
		return false;
	pressed |= pad_bits::cross;
	return true;
}

// An open dropdown, or the name editor in its place: Up/Down pick, Cross chooses, Circle closes it unchanged.
void pbd::session_runtime::practice_control_steps::navigate_dropdown(u16 pressed)
{
	if (store().set_name_input(pressed))
		return;
	const auto list = row_choices(practice.menu.row);
	const u32 count = static_cast<u32>(std::min(list.options.size(), pbd::practice::max_options));
	// The row can stop offering choices while the list is open (a native value became unreadable).
	if (!count)
	{
		practice.menu.dropdown_open = false;
		return;
	}
	if (pressed & (pad_bits::up | pad_bits::down))
	{
		practice.menu.dropdown_focus = pbd::practice::wrap_step(practice.menu.dropdown_focus, count, (pressed & pad_bits::down) != 0);
		calls().queue_sound(pbd::practice::native::sound::cursor);
	}
	else if (pressed & pad_bits::cross)
	{
		// An unavailable option stays highlighted and the list stays open.
		const u32 option = std::min(practice.menu.dropdown_focus, count - 1);
		if (list.options[option].enabled)
			choose_dropdown_option(option);
	}
	else if (pressed & pad_bits::circle)
	{
		calls().queue_sound(pbd::practice::native::sound::cancel);
		// Circle in a list of its own goes back to the first list, on the option that opened it.
		if (const auto opener = cursor().sub_list_opener(practice.menu.row); opener && practice.menu.dropdown_sub)
		{
			practice.menu.dropdown_sub = false;
			practice.menu.dropdown_focus = *opener;
		}
		else
			practice.menu.dropdown_open = false;
	}
}

void pbd::session_runtime::practice_control_steps::choose_dropdown_option(u32 option)
{
	const u32 row = practice.menu.row;
	// An option that opens a list of its own (Recording) shows that list in place of this one.
	if (cursor().sub_list_opener(row) == option && !practice.menu.dropdown_sub)
	{
		calls().queue_sound(pbd::practice::native::sound::confirm);
		practice.menu.dropdown_sub = true;
		const auto sub = row_choices(row);
		practice.menu.dropdown_focus = sub.options.empty() ? 0 : std::min<u32>(sub.current, static_cast<u32>(sub.options.size() - 1));
		return;
	}
	// A game option plays its confirm sound once the game accepts the commit; queuing one here too
	// would play it twice.
	if (practice.menu.page != category::practice_settings || !pbd::practice::game_option_row(practice.training_mode, row))
		calls().queue_sound(pbd::practice::native::sound::confirm);
	practice.menu.dropdown_open = false;
	choose_row(row, option);
}

// Category rail: Up/Down show another category's list, Right or Cross move into it, Circle resumes.
void pbd::session_runtime::practice_control_steps::navigate_categories(u16 pressed)
{
	pbd::practice::column_focus focus{true, practice.menu.page, practice.menu.row};
	switch (pbd::practice::rail_step(focus, pressed, category::count))
	{
	case pbd::practice::rail_action::resume:
		calls().queue_sound(pbd::practice::native::sound::cancel);
		pause_menu().resume_native();
		break;
	case pbd::practice::rail_action::moved:
		calls().queue_sound(pbd::practice::native::sound::cursor);
		practice.menu.page = focus.page;
		practice.menu.row = focus.row;
		practice.dummy.log(practice_row("practice_menu_open", index)
				.integer("page", practice.menu.page)
				.integer("pause", practice.native.paused ? 1u : 0u)
				.line());
		break;
	case pbd::practice::rail_action::entered:
		calls().queue_sound(pbd::practice::native::sound::confirm);
		practice.menu.rail_focus = false;
		practice.menu.row = 0;
		break;
	case pbd::practice::rail_action::none:
		break;
	}
}

// Cross on a row: a row with choices opens its dropdown on the option in effect, the others act at once.
void pbd::session_runtime::practice_control_steps::activate_practice_row()
{
	const u32 row = practice.menu.row, page = practice.menu.page;
	practice.menu.dropdown_sub = false;
	const auto list = row_choices(row);
	if (!list.options.empty())
	{
		if (!shown_row_enabled(row))
			return;
		calls().queue_sound(pbd::practice::native::sound::confirm);
		practice.menu.dropdown_open = true;
		practice.menu.dropdown_focus = std::min<u32>(list.current, static_cast<u32>(list.options.size() - 1));
		return;
	}
	// Restore Defaults is the last row of every settings category and asks first (Practice Settings'
	// Training Mode row is never it, even in a mode with no rows of its own).
	const bool training_mode = page == category::practice_settings && row == pbd::practice::practice_rows::mode;
	if (page <= category::display_settings && row + 1 == cursor().row_count() && !training_mode)
	{
		if (shown_row_enabled(row))
			pause_menu().open_confirm(pbd::practice::confirm_kind::restore_defaults);
		return;
	}
	switch (page)
	{
	case category::restart_settings:
		activate_restart_row(row);
		break;
	case category::character_selection:
		ask_selection(pbd::practice::confirm_kind::character_selection);
		break;
	case category::stage_selection:
		ask_selection(pbd::practice::confirm_kind::stage_selection);
		break;
	case category::move_list:
		if (!shown_row_enabled(row))
			break;
		if (pbd::practice::selection_gate_for(practice.dummy.state) == pbd::practice::selection_gate::stop_then_go)
			practice.dummy.stop_playback(index, "command_list", practice.chosen);
		practice.restart_contact();
		calls().queue_sound(pbd::practice::native::sound::confirm);
		calls().queue_native(pbd::practice::native::operation::command_list);
		break;
	case category::settings:
		// Settings opens over this menu; the window's GUI thread picks the request up within a few frames.
		calls().queue_sound(pbd::practice::native::sound::confirm);
		pbd::settings_menu::request_open();
		practice.dummy.log(practice_row("practice_settings_open", index).line());
		break;
	case category::exit_practice:
		pause_menu().open_confirm(pbd::practice::confirm_kind::exit_practice);
		break;
	default:
		break;
	}
}

void pbd::session_runtime::practice_control_steps::activate_restart_row(u32 row)
{
	namespace restart_rows = pbd::practice::restart_rows;
	if (row == restart_rows::restart)
		queue_reset(practice.restart.position, practice.restart.variant);
	else if (row == restart_rows::remember && pbd::game_lifecycle::requested() && can_change_situation())
	{
		calls().queue_sound(pbd::practice::native::sound::confirm);
		remember_position();
	}
}

// Selection stops playback before loading; a recording in progress stays in its current arena.
void pbd::session_runtime::practice_control_steps::ask_selection(pbd::practice::confirm_kind question)
{
	if (pbd::practice::selection_gate_for(practice.dummy.state) != pbd::practice::selection_gate::refuse)
	{
		pause_menu().open_confirm(question);
		return;
	}
	calls().queue_sound(pbd::practice::native::sound::cancel);
	practice.dummy.log(practice_row("practice_row_refused", index)
			.integer("page", practice.menu.page)
			.integer("state", static_cast<u32>(practice.dummy.state))
			.string("at", "row")
			.line());
}
