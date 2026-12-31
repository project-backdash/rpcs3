// Practice's pause menu opening and closing, its cursor, and the calls into the game that it queues.
#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_panel.h"
#include "Emu/PBD/emulator/practice/pbd_practice_paint.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/System.h"

using namespace pbd::session_runtime;

namespace category = pbd::practice::categories;

void pbd::session_runtime::practice_pause_menu::open_panel()
{
	menu.open = true;
	menu.page = category::practice_settings;
	menu.row = 0;
	menu.rail_focus = true;
	menu.dropdown_open = false;
	menu.move_list = {};
	menu.confirm = pbd::practice::confirm_kind::none;
	// Leaving the ready-to-record state returns to the Defense row of the slot that chose Record,
	// with the list focused.
	if (pbd::practice::defense_row(training_mode, menu.return_slot))
	{
		menu.page = category::practice_settings;
		menu.row = menu.return_slot;
		menu.rail_focus = false;
	}
	menu.return_slot = umax;
	if (menu.on_settings)
	{
		menu.page = category::settings;
		menu.row = 0;
		menu.rail_focus = true;
	}
	menu.by_escape = menu.on_settings;
	menu.on_settings = false;
	++menu.generation;
	calls.dummy.ignore_until_release = calls.dummy.pad != 0;
	calls.dummy.mask_ui = true;
	pause.requested = false;
	// The menu now owns the game's pause: a resume not sent yet, or one the game never took, must not close it from under the menu.
	pause.resume_native = false;
	pause.resume_injected = false;
	pause.resume_watch.clear();
	calls.dummy.log(practice_row("practice_menu_open", calls.index)
			.integer("page", menu.page)
			.integer("pause", native.paused ? 1u : 0u)
			.integer("flag", native.flag ? 1u : 0u)
			.boolean("ran", native.ran)
			.integer("counter", boundary_counter)
			.boolean("native_owner", true)
			.line());
}

void pbd::session_runtime::practice_pause_menu::close_panel()
{
	if (menu.open)
		calls.dummy.log(practice_row("practice_menu_close", calls.index)
				.integer("page", menu.page)
				.line());
	menu.open = false;
	menu.by_escape = false;
	menu.dropdown_open = false;
	if (memory)
		memory->set_editor.reset();
	// A move list still open when the menu closes another way keeps nothing: only Circle keeps its moves.
	menu.move_list = {};
	menu.confirm = pbd::practice::confirm_kind::none;
	view.native_menu = false;
	pbd::practice::input_claim().store(true, std::memory_order_release);
	calls.dummy.ignore_until_release = true;
	pbd::game_overlay::publish({});
}

void pbd::session_runtime::practice_pause_menu::resume_native()
{
	close_panel();
	// Close the game's pause menu with an ordinary START press before handing the controller to the dummy. A resume
	// already in flight is that press; a second one would pause the game again.
	if (pause.resume_watch.in_flight())
		return;
	pause.resume_watch.clear();
	pause.resume_native = native.paused;
	pause.resume_injected = false;
}

// Questions over the list open with No highlighted; Yes acts and No or Circle only close the dialog.
void pbd::session_runtime::practice_pause_menu::open_confirm(pbd::practice::confirm_kind kind)
{
	calls.queue_sound(pbd::practice::native::sound::confirm);
	menu.confirm = kind;
	menu.confirm_choice = pbd::practice::answer_no;
	calls.dummy.log(practice_row("practice_confirm_open", calls.index)
			.integer("page", menu.page)
			.integer("kind", static_cast<u32>(kind))
			.line());
}

// Rows in the category in view. Move List, Character Selection, Settings and Exit hold one action row each.
u32 pbd::session_runtime::menu_cursor::row_count() const
{
	switch (menu.page)
	{
	case category::practice_settings: return pbd::practice::practice_row_count(training_mode);
	case category::restart_settings: return pbd::practice::restart_rows::count;
	case category::display_settings: return pbd::practice::display_rows::count;
	case category::stage_selection: return pbd::practice::stage::row_count;
	default: return 1;
	}
}

// Up/Down in the list.
u32 pbd::session_runtime::menu_cursor::row_step(bool down) const
{
	return pbd::practice::wrap_step(menu.row, row_count(), down);
}

// The Defense row (a dummy_rows value) at a row of the category in view, if it is one.
std::optional<u32> pbd::session_runtime::menu_cursor::defense_row(u32 row) const
{
	if (menu.page != category::practice_settings)
		return std::nullopt;
	return pbd::practice::defense_row(training_mode, row);
}

// The action slot at the focused row, if the focused row is one of Defense's eight slots.
std::optional<u32> pbd::session_runtime::menu_cursor::focused_slot() const
{
	const auto defense = defense_row(menu.row);
	if (!defense || *defense >= pbd::practice::dummy_rows::slot_count)
		return std::nullopt;
	return defense;
}

// True when L1/R1 set the focused row's frequency: a filled dummy slot in Defense with the list focused.
// L1/R1 do nothing anywhere else.
bool pbd::session_runtime::menu_cursor::frequency_row() const
{
	const auto slot = focused_slot();
	return !menu.rail_focus && slot &&
	       menu.confirm == pbd::practice::confirm_kind::none &&
	       dummy.state != dummy_state::recording &&
	       (!dummy.slots[*slot].frames.empty() || !dummy.slots[*slot].moves.empty());
}

u32 pbd::session_runtime::menu_cursor::pointer_context() const
{
	// Each open dropdown or question is its own pointer scope, so a click queued before it opened cannot act on it.
	if (dummy.state == dummy_state::confirm)
		return pointer_take_question;
	if (menu.confirm != pbd::practice::confirm_kind::none)
		return pointer_question + menu.page;
	// The move list, open over the menu, is one more.
	if (menu.move_list.open)
		return pointer_move_list;
	if (memory && memory->set_editor)
		return pointer_set_editor + memory->set_editor->group;
	if (menu.dropdown_open)
		return (menu.dropdown_sub ? pointer_sub_dropdown : pointer_dropdown) + menu.page;
	if (frequency_row())
		return menu.page | ((*focused_slot() + 1) << 16);
	return menu.page;
}

// The option of a row's dropdown that opens a list of its own in place of the dropdown's: Offense's Action After a Hit or
// Block opens the recorded Dummy Actions from its Recording option. Circle there goes back to that option.
std::optional<u32> pbd::session_runtime::menu_cursor::sub_list_opener(u32 row) const
{
	if (menu.page == category::practice_settings && training_mode == pbd::practice::training_mode::offense &&
		row == pbd::practice::practice_rows::after_contact)
		return pbd::practice::reaction_recording_option;
	return std::nullopt;
}

void pbd::session_runtime::game_call_queue::queue_native(pbd::practice::native::operation kind, u32 value,
	pbd::practice::native::option choice)
{
	const pbd::practice::native::request command{kind, choice, value,
		static_cast<u64>(Emu.GetEmulationIdentifier()), index};
	if (kind == pbd::practice::native::operation::sound)
	{
		// The game's code cannot always be called at once, so every press queues a sound of its own; the limit only guards against
		// a queue that never empties.
		if (sounds.size() >= 128)
		{
			dummy.log(practice_row("practice_sound_overflow", index).line());
			return;
		}
		sounds.push_back(command);
		dummy.log(practice_row("practice_sound_queued", index)
				.integer("sound", value)
				.integer("pending", sounds.size())
				.line());
	}
	else
		request = command;
}

void pbd::session_runtime::game_call_queue::queue_sound(pbd::practice::native::sound value)
{
	queue_native(pbd::practice::native::operation::sound, static_cast<u32>(value));
}

std::optional<replay_control_result> pbd::session_runtime::game_call_runner::run(bool owned, bool& guest_called)
{
	const auto owner = pbd::practice::native::inspect(owned);
	guest_called = play_sounds(owner);
	if (!native.request)
		return std::nullopt;
	// A resume START waits for this queue to drain. Use the silent restore's boundary budget for menu calls too.
	const bool expired = !owned || native.request->generation != owner.generation ||
	                     menu.calls.index - native.request->boundary > practice_store::restore_limit;
	if (!expired && (!menu.calls.sounds.empty() || !owner.pause_acknowledged || !pbd::practice::native::boundary_ready(ppu)))
		return std::nullopt;
	// The request is taken off before the game's code is entered: a call that fails is reported and never repeated.
	auto command = *native.request;
	native.request.reset();
	const bool silent = command.kind == pbd::practice::native::operation::option_restore && menu.memory && menu.memory->restore_queued;
	if (expired)
	{
		menu.calls.dummy.log(practice_row("practice_native_expired", menu.calls.index).integer("queued", command.boundary).line());
		return outcome(command, {}, silent);
	}
	command.dispatch_at(menu.calls.index);
	guest_called = true;
	// A sound just played may have moved the game, so the request gets a reading of its own.
	const auto result = pbd::practice::native::execute(ppu, command, pbd::practice::native::inspect(owner.owned), native.load);
	if (silent)
		menu.memory->restore_accepted = result.accepted;
	using pbd::practice::native::operation;
	if (result.accepted && command.kind == operation::option_restore)
	{
		native.route.action_committed(pbd::practice::unpack_game_options(command.value).front());
		if (!silent)
			reactions.options_restored();
	}
	else if (result.accepted && command.kind == operation::option_commit)
	{
		reactions.option_accepted(command);
		if (command.choice == pbd::practice::native::option::action)
			native.route.action_committed(command.value);
	}
	menu.calls.dummy.log(practice_row("practice_native_call", menu.calls.index)
			.integer("operation", static_cast<u32>(command.kind))
			.integer("entry", result.entry)
			.boolean("accepted", result.accepted)
			.boolean("preserved", result.preserved)
			.boolean("readback", result.readback)
			.boolean("silent", silent)
			.line());
	return outcome(command, result, silent);
}

// Plays the queued menu sounds, at most four at a boundary, and says whether any played. A sound waits while the game's code
// cannot be called yet, and is dropped once the menu it belongs to is gone.
bool pbd::session_runtime::game_call_runner::play_sounds(const pbd::practice::native::owner_view& owner)
{
	while (!menu.calls.sounds.empty() && menu.calls.index - menu.calls.sounds.front().boundary > practice_store::restore_limit)
		menu.calls.sounds.pop_front();
	if (menu.calls.sounds.empty())
		return false;
	const bool menu_gone = !owner.practice || !owner.owned || menu.calls.sounds.front().generation != owner.generation;
	if (menu_gone || (!owner.pause_acknowledged && !menu.pause.requested))
	{
		menu.calls.dummy.log(practice_row("practice_sound_scope_ended", menu.calls.index)
				.integer("pending", menu.calls.sounds.size())
				.line());
		menu.calls.sounds.clear();
	}
	bool played = false;
	for (u32 count = 0; count < 4 && !menu.calls.sounds.empty() && owner.pause_acknowledged &&
						pbd::practice::native::boundary_ready(ppu);
		++count)
	{
		played = true;
		const auto command = menu.calls.sounds.front();
		menu.calls.sounds.pop_front();
		const auto heard = pbd::practice::native::execute(ppu, command, owner, native.load);
		menu.calls.dummy.log(practice_row("practice_native_call", menu.calls.index)
				.integer("operation", 0)
				.integer("value", command.value)
				.integer("entry", heard.entry)
				.boolean("accepted", heard.accepted)
				.boolean("preserved", heard.preserved)
				.boolean("readback", heard.readback)
				.integer("pending_sounds", menu.calls.sounds.size())
				.line());
	}
	return played;
}

// What an executed native call leaves behind: its toast and confirm sound (none for a silent restore), the screen a selection
// or the Command List opens, or the end of the run after a partial stage load.
std::optional<replay_control_result> pbd::session_runtime::game_call_runner::outcome(const pbd::practice::native::request& command,
	const pbd::practice::native::result& result, bool silent)
{
	if (!result.accepted)
	{
		if (!silent)
		{
			menu.view.show_notice("The game didn't accept that\tRestart Practice to try again", std::chrono::seconds(4));
		}
		if (result.load_started)
		{
			pbd_session_log.error("Practice stage load stopped after a partial resource request.");
			menu.close_panel();
			return replay_control_result::stopped;
		}
	}
	else if (command.kind == pbd::practice::native::operation::command_list ||
			 command.kind == pbd::practice::native::operation::character_select ||
			 command.kind == pbd::practice::native::operation::stage_load)
	{
		menu.close_panel();
		native.screen = command.kind == pbd::practice::native::operation::command_list ? screen_command_list :
		                command.kind == pbd::practice::native::operation::stage_load   ? screen_stage_load :
		                                                                                 screen_character_select;
		pbd::practice::paint::claim_paint(false, static_cast<u64>(Emu.GetEmulationIdentifier()));
	}
	else if (!silent && (command.kind == pbd::practice::native::operation::option_commit ||
							command.kind == pbd::practice::native::operation::option_restore))
	{
		if (menu.memory)
			menu.memory->options_chosen();
		menu.calls.queue_sound(pbd::practice::native::sound::confirm);
		if (command.kind == pbd::practice::native::operation::option_restore)
		{
			menu.view.show_notice("Defaults restored", std::chrono::seconds(3));
		}
	}
	return std::nullopt;
}

// Only the main thread may stop the emulation, so this returns at once and the game ends a moment later.
void pbd::session_runtime::close_practice_game()
{
	Emu.CallFromMainThread([]()
		{
			Emu.Kill(true, false);
		});
}
