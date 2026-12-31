// The menu rows that save and load a set of the dummy's recordings.
#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/util/pbd_file_host.h"

auto pbd::session_runtime::memory_steps::set_choices(bool loading) -> choice_list
{
	choice_list out;
	const auto* memory = pause_menu.memory;
	if (!memory || !memory->dummy)
		return out;
	const auto character = *memory->dummy;
	const auto selected = memory->set_position.find(character);
	out.current = selected == memory->set_position.end() ? 0 : selected->second;
	const bool busy = settings.dummy.state != dummy_state::idle || memory->sets.pending(character);
	for (u32 position = 0; position < practice_store::recording_set_count; ++position)
	{
		pbd::practice::menu_option next;
		const auto* saved = memory->sets.find(character, position);
		const auto name = practice_store::set_name(saved, position);
		next.text = pbd::practice::menu::shortened(name, 22);
		next.note = saved ? fmt::format("%u actions", practice_store::action_count(saved->content)) : "Empty";
		next.help = loading ? "Replace the eight current actions and their playback settings with this set." :
		                      "Choose a name, then save the eight current actions and their playback settings.";
		if (saved)
			next.help = name + " | Saved " + saved->saved_at.substr(0, 10) + ". " + next.help;
		next.enabled = !busy && (!loading || saved);
		out.options.push_back(std::move(next));
	}
	return out;
}

void pbd::session_runtime::memory_steps::choose_set(bool loading, u32 position)
{
	auto* memory = pause_menu.memory;
	if (!memory || !memory->dummy || settings.dummy.state != dummy_state::idle || memory->sets.pending(*memory->dummy) ||
		!practice_store::valid_set_position(*memory->dummy, position))
		return;
	practice_store::set_content live{settings.memory_slots(*memory->dummy), settings.defense};
	if (loading)
	{
		if (!memory->sets.find(*memory->dummy, position))
			return;
		memory->load_set_requested = std::pair{*memory->dummy, position};
		if (memory->sets.changed(live))
			pause_menu.open_confirm(pbd::practice::confirm_kind::load_recordings);
		else
			load_set();
		return;
	}
	const auto* saved = memory->sets.find(*memory->dummy, position);
	memory->set_editor = pbd::practice::recording_name_editor{*memory->dummy, position, 0, 0,
		saved ? practice_store::set_name(saved, position) : std::string{}};
	pause_menu.menu.dropdown_open = true;
	pause_menu.menu.dropdown_focus = 0;
}

bool pbd::session_runtime::memory_steps::set_name_input(u16 pressed)
{
	auto* memory = pause_menu.memory;
	if (!memory || !memory->set_editor)
		return false;
	auto& editor = *memory->set_editor;
	if (memory->dummy != editor.character || !pause_menu.menu.dropdown_open)
	{
		memory->set_editor.reset();
		return false;
	}
	const auto cancel = [&]
	{
		pause_menu.menu.dropdown_focus = editor.position;
		memory->set_editor.reset();
	};
	if (pressed & (pad_bits::up | pad_bits::down))
	{
		pause_menu.menu.dropdown_focus = pbd::practice::wrap_step(pause_menu.menu.dropdown_focus,
			static_cast<u32>(editor.choices().size()), (pressed & pad_bits::down) != 0);
		pause_menu.calls.queue_sound(pbd::practice::native::sound::cursor);
	}
	else if (pressed & pad_bits::circle)
	{
		pause_menu.calls.queue_sound(pbd::practice::native::sound::cancel);
		if (editor.back())
			pause_menu.menu.dropdown_focus = editor.focus;
		else
			cancel();
	}
	else if (pressed & pad_bits::cross)
	{
		const auto options = editor.choices();
		if (pause_menu.menu.dropdown_focus >= options.size() || !options[pause_menu.menu.dropdown_focus].enabled)
			return true;
		pause_menu.calls.queue_sound(pbd::practice::native::sound::confirm);
		const auto result = editor.choose(pause_menu.menu.dropdown_focus);
		pause_menu.menu.dropdown_focus = editor.focus;
		if (result == pbd::practice::recording_name_editor::result::cancel)
			cancel();
		else if (result == pbd::practice::recording_name_editor::result::save)
		{
			pause_menu.menu.dropdown_open = false;
			if (memory->sets.find(editor.character, editor.position))
				pause_menu.open_confirm(pbd::practice::confirm_kind::save_recordings);
			else
				save_set();
		}
	}
	return true;
}

void pbd::session_runtime::memory_steps::save_set()
{
	auto* memory = pause_menu.memory;
	if (!memory || !memory->set_editor)
		return;
	const auto editor = *memory->set_editor;
	if (memory->dummy != editor.character || settings.dummy.state != dummy_state::idle)
	{
		memory->set_editor.reset();
		return;
	}
	const auto name = editor.name();
	const bool queued = memory->sets.submit(memory->files, memory->root.parent_path(), editor.position,
		{settings.memory_slots(editor.character), settings.defense}, pbd::file_host::utc_now(), name);
	if (queued)
	{
		memory->set_position[editor.character] = editor.position;
		memory->set_editor.reset();
	}
	pause_menu.menu.dropdown_open = !queued;
	pause_menu.menu.dropdown_focus = 0;
	settings.view.show_notice(queued ? fmt::format("Saving %s...", name) : "Could not save recordings", std::chrono::seconds(3));
}

void pbd::session_runtime::memory_steps::load_set()
{
	auto* memory = pause_menu.memory;
	if (!memory || !memory->load_set_requested)
		return;
	const auto [character, position] = *memory->load_set_requested;
	memory->load_set_requested.reset();
	if (memory->dummy != character || settings.dummy.state != dummy_state::idle)
		return;
	const auto chosen = memory->sets.select(character, position);
	if (!chosen)
		return;
	auto rows = settings.memory_rows();
	rows.defense = chosen->playback;
	practice_store::drop_empty_reaction(rows.offense, chosen->actions);
	settings.memory_apply(rows, chosen->actions);
	save();
	memory->set_position[character] = position;
	settings.view.show_notice(practice_store::set_name(memory->sets.find(character, position), position) + " loaded", std::chrono::seconds(3));
	settings.dummy.log(practice_row("practice_set_loaded", settings.index)
			.integer("character", character)
			.integer("set", position + 1)
			.line());
}

void pbd::session_runtime::memory_steps::poll_sets()
{
	auto* memory = pause_menu.memory;
	if (!memory)
		return;
	for (const auto& done : memory->sets.poll())
	{
		settings.dummy.log(practice_row("practice_set_saved", settings.index)
				.integer("character", done.character)
				.integer("set", done.position + 1)
				.boolean("saved", done.saved)
				.line());
		if (done.saved && memory->dummy == done.character)
			settings.view.show_notice(practice_store::set_name(memory->sets.find(done.character, done.position), done.position) + " saved",
				std::chrono::seconds(3));
	}
	if (memory->dummy && memory->sets.take_failure(*memory->dummy))
		settings.view.show_notice("Could not save recordings", std::chrono::seconds(3));
}
