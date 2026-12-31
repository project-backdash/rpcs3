// Practice's menu beside its settings rows: the move list, Restore Defaults and the confirmation dialogs.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/session/pbd_host_entropy.h"

namespace category = pbd::practice::categories;

// Opens the move list over the menu for a Defense slot (0..7) or Offense's Action After a Hit or Block, with the moves
// already chosen for it on.
void pbd::session_runtime::move_list_menu::open(u32 target)
{
	namespace view = pbd::practice::move_list_view;
	auto rows = pbd::practice::dummy_move::list_rows(settings.move_bank.get());
	if (rows.empty())
	{
		calls.queue_sound(pbd::practice::native::sound::cancel);
		settings.view.show_notice("The move list is available once both fighters have loaded", std::chrono::seconds(3));
		return;
	}
	std::vector<u32> chosen;
	if (target == view::offense_target)
	{
		const auto& reactions = settings.move_bank.get().reactions;
		for (const auto* reaction : {&reactions.after_guard, &reactions.after_hit})
			if (reaction->kind == pbd::practice::dummy_move::source::moves)
				chosen.insert(chosen.end(), reaction->ids.begin(), reaction->ids.end());
	}
	else if (target < settings.dummy.slots.size())
		chosen = settings.dummy.slots[target].moves;
	else
		return;
	list.open_on(target, std::move(rows), std::move(chosen));
	settings.dummy.log(practice_row("practice_move_list_open", settings.index)
			.integer("target", target)
			.integer("rows", static_cast<u32>(list.rows.size()))
			.integer("on", static_cast<u32>(list.chosen.size()))
			.line());
}

// Circle closes the move list with the moves that are on: they become the slot's action or the reaction. With none on, a
// slot plays its recording again (or is empty) and the reaction is None.
void pbd::session_runtime::move_list_menu::close()
{
	namespace view = pbd::practice::move_list_view;
	list.open = false;
	if (!list.can_apply())
	{
		list.rows.clear();
		return;
	}
	const auto chosen = list.chosen;
	const auto name = list.chosen_name();
	const std::string what = chosen.empty()     ? std::string("No moves") :
	                         chosen.size() == 1 ? pbd::practice::menu::shortened(name, 40) :
	                                              fmt::format("%u moves, one at random", static_cast<u32>(chosen.size()));
	if (list.target == view::offense_target)
	{
		react_with(chosen);
		settings.view.show_notice("Action After a Hit or Block\t" + what, std::chrono::seconds(3));
	}
	else if (list.target < settings.dummy.slots.size())
	{
		auto& slot = settings.dummy.slots[list.target];
		slot.moves = chosen;
		slot.move_sequence.clear();
		if (slot.moves.empty() && slot.frames.empty())
			settings.offense.reaction.slot_emptied(list.target);
		settings.dummy.pick_slot_move(list.target, settings.move_bank);
		settings.dummy.slot_changed(list.target);
		settings.view.show_notice(dummy_slot_name(list.target) + "\t" + what, std::chrono::seconds(3));
	}
	settings.dummy.log(practice_row("practice_move_list_close", settings.index)
			.integer("target", list.target)
			.integer("on", static_cast<u32>(chosen.size()))
			.line());
	list.rows.clear();
}

// Offense's Action After a Hit or Block with these moves, one of them at random each time; with none it is None, unless the
// row stands on something else.
void pbd::session_runtime::move_list_menu::react_with(const std::vector<u32>& chosen)
{
	using pbd::practice::after_contact;
	using pbd::practice::dummy_move::source;
	if (!chosen.empty())
	{
		settings.move_bank.get().reactions = {{source::moves, 0, chosen}, {source::moves, 0, chosen}};
		settings.offense.reaction.kind = after_contact::moves;
	}
	else if (settings.offense.reaction.kind == after_contact::moves)
	{
		settings.move_bank.get().reactions = {};
		settings.offense.reaction.kind = after_contact::none;
	}
	settings.offense_off = false;
	if (settings.dummy.state == dummy_state::playing)
		settings.dummy.stop_playback(settings.index, "offense_setting", settings.chosen);
	settings.contact.reset();
	settings.options.movement_refresh();
}

// The move list's controls: Up/Down a move, Left/Right a page, L1/R1 a category, Cross a move
// on or off, Circle or START closes it with the moves that are on.
void pbd::session_runtime::move_list_menu::input(u16 pressed, bool select)
{
	if (pressed & (pad_bits::up | pad_bits::down))
	{
		list.step((pressed & pad_bits::down) != 0);
		calls.queue_sound(pbd::practice::native::sound::cursor);
	}
	else if (pressed & (pad_bits::left | pad_bits::right))
	{
		list.page((pressed & pad_bits::right) != 0);
		calls.queue_sound(pbd::practice::native::sound::cursor);
	}
	else if (pressed & (pad_bits::l1 | pad_bits::r1))
	{
		list.category((pressed & pad_bits::r1) != 0);
		calls.queue_sound(pbd::practice::native::sound::cursor);
	}
	else if (pressed & pad_bits::cross)
		calls.queue_sound(list.toggle() ? pbd::practice::native::sound::confirm : pbd::practice::native::sound::cancel);
	else if ((pressed & pad_bits::circle) || (!select && (pressed & pad_bits::start)))
	{
		calls.queue_sound(pbd::practice::native::sound::confirm);
		close();
	}
}

// The dummy neither records nor plays, or plays only Offense's own Movement, which is a setting rather than a
// session and stops for Offense's Restore Defaults.
bool pbd::session_runtime::practice_control_steps::dummy_settled()
{
	return practice.dummy.state == dummy_state::idle ||
	       (practice.dummy.state == dummy_state::playing && practice.training_mode == pbd::practice::training_mode::offense);
}

void pbd::session_runtime::practice_control_steps::dummy_settle(const char* reason)
{
	practice.reactions.stop();
	if (practice.dummy.state == dummy_state::playing && dummy_settled())
		practice.dummy.stop_playback(index, reason, practice.chosen);
}

// Restore Defaults for the page in view; recordings and a remembered position are kept.
void pbd::session_runtime::practice_control_steps::restore_defaults()
{
	const u32 page = practice.menu.page;
	// The game's options are written later, and the player is told then.
	bool native_pending = false;
	if (page == category::practice_settings && practice.training_mode == pbd::practice::training_mode::offense)
	{
		const auto queued = restore_game_options();
		if (!queued)
		{
			calls().queue_sound(pbd::practice::native::sound::cancel);
			practice.view.show_notice("The game's practice options can't be read right now", std::chrono::seconds(3));
			return;
		}
		native_pending = *queued;
		settings().restore_offense_defaults();
		if (!native_pending)
			practice.reactions.options_restored();
	}
	else if (page == category::restart_settings)
		restart_settings(practice.menu.row).restore_defaults();
	else if (page == category::practice_settings && practice.training_mode == pbd::practice::training_mode::defense)
		settings().restore_defense_defaults();
	else if (page == category::display_settings)
		display_settings(practice.menu.row).restore_defaults();
	else
		return;
	practice.dummy.log(practice_row("practice_restore_defaults", index)
			.integer("page", page)
			.boolean("native", native_pending)
			.line());
	if (native_pending)
		return;
	calls().queue_sound(pbd::practice::native::sound::confirm);
	practice.view.show_notice("Defaults restored", std::chrono::seconds(3));
}

// The game's own practice options, back to the values they had when Practice opened, in one write. Whether one was needed;
// nothing when they cannot be read. They stay locked while the dummy records or plays, as their rows are; Offense's
// movement stops for the restore instead.
std::optional<bool> pbd::session_runtime::practice_control_steps::restore_game_options()
{
	dummy_settle("restore_defaults");
	const auto current = practice.dummy.state == dummy_state::idle ? game_values() : std::nullopt;
	if (!practice.menu.game_defaults || !current)
		return std::nullopt;
	// Counter Hit's Random reads as Off but may have left On in the game, so it always takes the restore.
	if (*current == *practice.menu.game_defaults && !practice.reactions.counter_hit.random)
		return false;
	calls().queue_native(pbd::practice::native::operation::option_restore, pbd::practice::pack_game_options(*practice.menu.game_defaults));
	return true;
}

// Whether the row as the player sees it (the published panel of this menu visit) is available.
bool pbd::session_runtime::practice_control_steps::shown_row_enabled(u32 row)
{
	const auto shown = pbd::game_overlay::load();
	const u32 base = practice.view.mouse_row_base;
	return shown.generation == practice.menu.generation && row >= base && row - base < shown.row_count && shown.rows[row - base].enabled;
}

void pbd::session_runtime::practice_control_steps::queue_selection(bool characters)
{
	const auto gate = pbd::practice::selection_gate_for(practice.dummy.state);
	if (gate == pbd::practice::selection_gate::refuse)
	{
		calls().queue_sound(pbd::practice::native::sound::cancel);
		return;
	}
	const auto stage = pbd::practice::stage::resolve(practice.menu.row,
		!characters && practice.menu.row == pbd::practice::stage::random_row ? host_random_word() : 0);
	if (!characters && !stage)
	{
		calls().queue_sound(pbd::practice::native::sound::cancel);
		return;
	}
	if (gate == pbd::practice::selection_gate::stop_then_go)
		practice.dummy.stop_playback(index, "selection", practice.chosen);
	// The game's call clears its practice data: Practice's memory saves what is shown now, and reads the game's options again
	// only once the next fight has its saved ones back.
	if (auto* memory = practice_memory)
	{
		store().save();
		memory->applied_match = ~0u;
	}
	calls().queue_sound(pbd::practice::native::sound::confirm);
	calls().queue_native(characters ? pbd::practice::native::operation::character_select :
									  pbd::practice::native::operation::stage_load,
		characters ? 0 : *stage);
	practice.dummy.log(practice_row("practice_selection_queued", index)
			.boolean("characters", characters)
			.integer("stage", characters ? 0 : *stage)
			.line());
}

void pbd::session_runtime::practice_control_steps::answer_confirm(bool yes)
{
	const auto kind = practice.menu.confirm;
	practice.menu.confirm = pbd::practice::confirm_kind::none;
	practice.dummy.log(practice_row("practice_confirm_answer", index)
			.integer("page", practice.menu.page)
			.integer("kind", static_cast<u32>(kind))
			.boolean("yes", yes)
			.line());
	if (!yes)
	{
		if (kind == pbd::practice::confirm_kind::load_recordings && practice_memory)
			practice_memory->load_set_requested.reset();
		if (kind == pbd::practice::confirm_kind::save_recordings && practice_memory && practice_memory->set_editor)
		{
			practice.menu.dropdown_open = true;
			practice.menu.dropdown_focus = 0;
		}
		calls().queue_sound(pbd::practice::native::sound::cancel);
		return;
	}
	using pbd::practice::confirm_kind;
	switch (kind)
	{
	case confirm_kind::restore_defaults: restore_defaults(); break;
	case confirm_kind::character_selection:
	case confirm_kind::stage_selection:
		queue_selection(kind == confirm_kind::character_selection);
		break;
	case confirm_kind::exit_practice: leave(); break;
	case confirm_kind::load_recordings: store().load_set(); break;
	case confirm_kind::save_recordings: store().save_set(); break;
	case confirm_kind::none: break;
	}
}
