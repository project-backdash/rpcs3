// Practice's settings between launches: a new fight brings its dummy's saved rows and slots and the saved game options, and a
// change is handed to the store's writer.
#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/util/pbd_file_host.h"

namespace pbd::practice_store
{
	memory::load_report memory::load(std::filesystem::path store, const aside_function& aside)
	{
		root = std::move(store);
		load_report out;
		auto stored = load_profile(root, aside);
		out.saved_profile = stored.state == load_state::loaded;
		if (stored.state != load_state::loaded && stored.state != load_state::absent)
			out.refused.push_back({profile_path(root), "profile.json", stored.error, stored.state == load_state::set_aside});
		saved = std::move(stored.value);
		auto recorded = load_library(root, aside);
		library = std::move(recorded.dummies);
		out.refused.insert(out.refused.end(), recorded.refused.begin(), recorded.refused.end());
		sets.read(root.parent_path(), aside);
		out.refused.insert(out.refused.end(), sets.refused.begin(), sets.refused.end());
		for (const auto& each : out.refused)
			if (!each.set_aside)
				files.keep(each.file);
		return out;
	}

	void memory::autosave(profile current, std::optional<recordings> current_slots, const std::string& when)
	{
		if (current.options)
			current.options = restorable_options(*current.options);
		// Each future describes the current cache value. Consume it before updating the cache so an older success
		// cannot clear a newer change; failures stay dirty even after the active dummy changes.
		note_finished_writes();
		take_changes(std::move(current), std::move(current_slots));
		write_changes(when);
	}

	void memory::note_finished_writes()
	{
		const auto finished = [](const std::future<bool>& write)
		{
			return write.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
		};
		if (profile_write.valid() && finished(profile_write))
			profile_dirty = !profile_write.get();
		for (auto next = slot_writes.begin(); next != slot_writes.end();)
		{
			if (!finished(next->second))
			{
				++next;
				continue;
			}
			if (next->second.get())
				dirty_slots.erase(next->first);
			next = slot_writes.erase(next);
		}
	}

	void memory::take_changes(profile current, std::optional<recordings> current_slots)
	{
		if (current != saved)
		{
			saved = std::move(current);
			profile_dirty = true;
			profile_write = {};
		}
		if (!current_slots)
			return;
		const auto character = current_slots->character;
		const auto found = library.find(character);
		if (found != library.end() && found->second == *current_slots)
			return;
		library[character] = std::move(*current_slots);
		dirty_slots.insert(character);
		slot_writes.erase(character);
	}

	void memory::write_changes(const std::string& when)
	{
		if (profile_dirty && !profile_write.valid())
			profile_write = files.submit(profile_path(root), [value = saved, when]
				{
					return serialize(value, when);
				});
		for (const auto character : dirty_slots)
			if (!slot_writes.contains(character))
				slot_writes[character] = files.submit(recordings_path(root, character), [value = library.at(character), when]
					{
						return serialize(value, when);
					});
	}
} // namespace pbd::practice_store

// The saved game options' restore holds the game's pause as Practice's own while it waits for the pause and the native call.
bool pbd::session_runtime::memory_steps::holds_pause() const
{
	const auto* memory = pause_menu.memory;
	return memory && memory->restore && memory->restore_requested;
}

// Practice's memory at a fresh boundary: a new fight brings its dummy's saved rows and slots and the saved game options, and
// changes are looked for every save_interval boundaries. The tables that name a dummy's base character are read at the select.
void pbd::session_runtime::memory_steps::at_boundary()
{
	auto* memory = pause_menu.memory;
	if (!memory)
		return;
	u32 scene = 0;
	poll_sets();
	if (!memory->tables && read_word(pbd::supported_game::scene_address, scene) && scene == pbd::supported_game::scene::character_select)
		memory->tables = pbd::hidden_selection::read_native_tables();
	// The fight that a selection leaves is no new one: the game clears its practice data as soon as it takes the request.
	const bool leaving = pause_menu.native.request || pause_menu.native.screen != screen_none;
	if (settings.view.fight_live && !leaving && memory->applied_match != matches && settings.dummy.state == dummy_state::idle)
		new_fight();
	restore_options();
	if (settings.index >= memory->next_check || settings.index + practice_store::save_interval < memory->next_check)
	{
		memory->next_check = settings.index + practice_store::save_interval;
		save();
	}
}

// A fight's first live boundary. Restore Defaults' values are taken before anything is restored,
// a new dummy brings its own rows and slots, and saved game options that differ are restored through a silent pause.
void pbd::session_runtime::memory_steps::new_fight()
{
	auto& memory = *pause_menu.memory;
	const auto current = read_game_options(pause_menu.native, settings.reactions);
	if (!pause_menu.menu.game_defaults && current)
		pause_menu.menu.game_defaults = current;
	const auto dummy = dummy_row();
	if (settings.dummy.enabled && memory.tables)
	{
		// The select can still be settling. Retry on a live boundary without taking the pause.
		if (!dummy)
			return;
		const u32 character = memory.tables->characters[*dummy].character;
		if (character < practice_store::character_count && memory.dummy != character)
			new_dummy(character);
	}
	// Until the first comparison is possible, save() must not replace the player's choices with the game's defaults.
	if (memory.saved.options && !current)
		return;
	memory.options_chosen();
	if (memory.saved.options && *current != *memory.saved.options)
	{
		memory.restore = pbd::practice::pack_game_options(*memory.saved.options);
		memory.restore_from = settings.index;
		memory.restore_requested = memory.restore_queued = false;
	}
	// Set last: the previous dummy's save above must not read this fight's options as its own.
	memory.applied_match = matches;
	settings.dummy.log(practice_row("practice_memory_fight", settings.index)
			.integer("match", matches)
			.boolean("pick_read", dummy.has_value())
			.integer("dummy", memory.dummy ? static_cast<int>(*memory.dummy) : -1)
			.boolean("restore_options", memory.restore.has_value())
			.line());
}

// Slots follow the dummy character: the live dummy's rows and slots are saved first, then the new dummy's come back (or the
// slots start empty), and an Offense reaction naming an empty slot becomes None.
void pbd::session_runtime::memory_steps::new_dummy(u32 character)
{
	auto& memory = *pause_menu.memory;
	memory.set_editor.reset();
	memory.load_set_requested.reset();
	if (memory.dummy)
		save();
	const auto found = memory.library.find(character);
	const auto slots = found != memory.library.end() ? found->second : practice_store::empty_recordings(character);
	const auto saved = memory.saved.dummies.find(character);
	auto rows = saved != memory.saved.dummies.end() ? saved->second : practice_store::dummy_rows{};
	practice_store::drop_empty_reaction(rows.offense, slots);
	memory.sets.begin_character({slots, rows.defense});
	settings.memory_apply(rows, slots);
	memory.dummy = character;
	settings.dummy.log(practice_row("practice_memory_dummy", settings.index)
			.integer("character", character)
			.boolean("saved_slots", found != memory.library.end())
			.integer("filled", settings.dummy.saved())
			.line());
}

void pbd::session_runtime::dummy_settings::memory_apply(
	const practice_store::dummy_rows& rows, const practice_store::recordings& slots)
{
	using pbd::practice::after_contact;
	reactions.stop();
	move_bank.get().reactions = rows.reactions;
	defense = rows.defense;
	offense = rows.offense;
	// Only a technique is a Movement Technique; a plain input in a saved file (a sidestep, a crouch) is Neutral.
	if (!pbd::practice::movement::is_technique(offense.movement))
		offense.movement = pbd::practice::movement::preset::none;
	// Moves are the reaction exactly when moves are chosen: a Moves row without any reads as None.
	if (rows.reactions.enabled())
		offense.reaction.kind = after_contact::moves;
	else if (offense.reaction.kind == after_contact::moves)
		offense.reaction.kind = after_contact::none;
	offense_off = false;
	contact.reset();
	interval = slots.interval;
	for (u32 i = 0; i < practice_store::slot_count; ++i)
	{
		auto& slot = dummy.slots[i];
		const auto& saved = slots.slots[i];
		slot.frames.assign(saved.words.begin(), saved.words.end());
		slot.side.reset();
		slot.leading_neutral_frames = saved.leading_neutral;
		slot.trailing_neutral_frames = saved.trailing_neutral;
		slot.stop_chord_frames = saved.stop_chord;
		slot.trim_neutral = saved.trim;
		slot.name = saved.name;
		slot.frequency = saved.frequency;
		slot.moves = saved.moves;
		slot.move_sequence.clear();
	}
	slot_moves_epoch = ~0u;
	options.movement_refresh();
}

pbd::practice_store::dummy_rows pbd::session_runtime::dummy_settings::memory_rows()
{
	return {offense, defense, move_bank.get().reactions};
}

pbd::practice_store::recordings pbd::session_runtime::dummy_settings::memory_slots(u32 character)
{
	auto out = practice_store::empty_recordings(character);
	out.interval = interval;
	for (u32 i = 0; i < practice_store::slot_count; ++i)
	{
		const auto& slot = dummy.slots[i];
		auto& saved = out.slots[i];
		saved.words = slot.frames;
		saved.leading_neutral = slot.leading_neutral_frames;
		saved.trailing_neutral = slot.trailing_neutral_frames;
		saved.stop_chord = slot.stop_chord_frames;
		saved.trim = slot.trim_neutral;
		saved.name = slot.name;
		saved.frequency = slot.frequency;
		saved.moves = slot.moves;
	}
	return out;
}

// Builds the profile and the live dummy's slots from the current settings and hands a change to the writer, which makes the text
// and writes it off this thread. The game's options count only once the fight's saved ones are back in place.
void pbd::session_runtime::memory_steps::save()
{
	auto& memory = *pause_menu.memory;
	auto profile = memory.saved;
	profile.mode = pause_menu.training_mode == pbd::practice::training_mode::defense ? pbd::practice::training_mode::defense :
	                                                                                   pbd::practice::training_mode::offense;
	profile.displays = settings.view.displays;
	profile.restart = practice_store::saved_restart(restart.position);
	profile.dummy_back = restart.variant.dummy_back;
	profile.switch_positions = restart.variant.switched;
	profile.input_delay = settings.input_delay_frames;
	profile.guard = settings.reactions.guard.option;
	profile.counter_hit_random = settings.reactions.counter_hit.random;
	profile.options = memory.options_to_save(matches, [&] { return read_game_options(pause_menu.native, settings.reactions); });
	if (memory.dummy)
		profile.dummies[*memory.dummy] = settings.memory_rows();
	std::optional<practice_store::recordings> slots;
	if (memory.dummy && settings.dummy.enabled)
		slots = settings.memory_slots(*memory.dummy);
	memory.autosave(std::move(profile), std::move(slots), pbd::file_host::utc_now());
}

// Restores the saved game options through the stock commit while the pause is Practice's; given up after restore_limit
// boundaries.
void pbd::session_runtime::memory_steps::restore_options()
{
	auto& memory = *pause_menu.memory;
	if (!memory.restore)
		return;
	if (settings.index - memory.restore_from > practice_store::restore_limit || !in_match)
	{
		end_restore("not_run");
		return;
	}
	const bool calm = !pause_menu.pause.resume_settling(pause_menu.native.paused) && !restart.reset_request && pause_menu.native.screen == screen_none &&
	                  pause_menu.native.pause_valid;
	if (!memory.restore_requested)
	{
		if (calm && !pause_menu.menu.open && settings.dummy.state == dummy_state::idle && !pause_menu.native.paused &&
			!pause_menu.pause.requested && !pause_menu.pause.resume_native)
		{
			memory.restore_requested = true;
			pause_menu.pause.requested = true;
			pause_menu.pause.injected = false;
		}
		return;
	}
	if (!memory.restore_queued)
	{
		if (calm && pause_menu.native.paused && !pause_menu.native.request)
		{
			pause_menu.calls.queue_native(pbd::practice::native::operation::option_restore, *memory.restore);
			memory.restore_queued = true;
			memory.restore_accepted = false;
		}
		return;
	}
	if (!pause_menu.native.request)
		end_restore(memory.restore_accepted ? nullptr : "refused");
}

void pbd::session_runtime::memory_steps::end_restore(const char* reason)
{
	auto& memory = *pause_menu.memory;
	const bool requested = memory.restore_requested;
	memory.finish_restore(!reason);
	// A restore that is given up must not run later either.
	if (reason && memory.restore_queued)
		pause_menu.calls.request.reset();
	memory.restore_requested = memory.restore_queued = false;
	// A menu the player opened meanwhile keeps the pause; otherwise the fight resumes through an ordinary START.
	if (requested && !pause_menu.menu.open)
	{
		pause_menu.pause.requested = false;
		if (pause_menu.native.paused)
			pause_menu.resume_native();
	}
	settings.dummy.log(practice_row("practice_memory_options", settings.index)
			.string("outcome", reason ? reason : "restored")
			.line());
}
