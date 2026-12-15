// Practice's dummy recording and its helpers: the slots, the take in progress, the sides and moves read from the
// game, and the dummy log; Practice's memory of its settings and Continue's select.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace
{
	struct practice_values
	{
		pbd::session_runtime::practice_state& practice;
		u32 practice_dummy_saved()
		{
			u32 count = 0;
			for (const auto& slot : practice.dummy.slots)
				count += !slot.frames.empty() || !slot.moves.empty();
			return count;
		}
		std::string practice_record_name()
		{
			return fmt::format("Dummy Action %u", practice.dummy.slot_index + 1);
		}
		u32 practice_record_log_slot()
		{
			return practice.dummy.slot_index + 1;
		}
		u32 practice_record_row()
		{
			return pbd::practice::practice_rows::first + practice.dummy.slot_index;
		}
		void practice_clear_pending()
		{
			practice.dummy.pending.words.clear();
			practice.dummy.pending.leading = 0;
			practice.dummy.pending.trailing = 0;
			practice.dummy.pending.chord = 0;
		}
		u32 practice_dummy_random()
		{
			u32 x = practice.dummy.rng;
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			practice.dummy.rng = x ? x : 0x6d2b79f5u;
			return practice.dummy.rng;
		}
		void practice_dummy_log(std::string text)
		{
			if (practice.dummy.file)
				practice.dummy.file.write(text.data(), text.size());
		}
		void practice_capture_mark(const char* kind, u32 index)
		{
			pbd::practice::native::frame_reset();
			practice.lessons.invalidate_capture();
			auto& capture = practice.inputs;
			if (!capture.active())
				return;
			capture.last = {};
			practice.movement.moves_logged = {};
			capture.append(fmt::format("{\"type\":\"%s\",\"frame\":%u,\"boundary\":%u}\n", kind, practice.input_frame, index));
		}
	};
} // namespace

u32 pbd::session_runtime::practice_steps::practice_dummy_saved()
{
	return practice_values{practice}.practice_dummy_saved();
}

std::string pbd::session_runtime::practice_steps::practice_record_name()
{
	return practice_values{practice}.practice_record_name();
}

u32 pbd::session_runtime::practice_steps::practice_record_log_slot()
{
	return practice_values{practice}.practice_record_log_slot();
}

// The Practice Settings row (in Defense) of the slot whose take is being recorded.
u32 pbd::session_runtime::practice_steps::practice_record_row()
{
	return practice_values{practice}.practice_record_row();
}

// Measures the neutral ends of the take in progress, inside the stop chord's tail.
void pbd::session_runtime::practice_steps::practice_measure_pending()
{
	practice.dummy.pending.leading = static_cast<u32>(pbd::practice::controls::leading_neutral_frames(practice_pending_body()));
	practice.dummy.pending.trailing = static_cast<u32>(pbd::practice::controls::trailing_neutral_frames(practice_pending_body()));
}

// Empties the take in progress (its words, neutral ends and stop-chord tail).
void pbd::session_runtime::practice_steps::practice_clear_pending()
{
	practice_values{practice}.practice_clear_pending();
}

bool pbd::session_runtime::practice_steps::practice_can_change_situation()
{
	// An unfinished recording belongs to one continuous situation; moving its anchor would splice two worlds into one take.
	return practice.native.pause_valid && engine.session.in_match && practice.dummy.state != dummy_state::recording;
}

// Recorded actions play in Defense only; Offense playback is its Movement alone.
bool pbd::session_runtime::practice_steps::practice_dummy_available()
{
	if (practice.training_mode != pbd::practice::training_mode::defense)
		return false;
	std::array<unsigned, 8> weights{};
	for (u32 i = 0; i < weights.size(); ++i)
		if (practice_slot_playable(practice.dummy.slots[i]))
			weights[i] = practice.dummy.slots[i].frequency;
	return pbd::practice::controls::playback_available(weights, practice.play_mode, practice.dummy.slot_index);
}

// Defense has recorded actions, but every one is at Frequency 0, so none is ever chosen.
bool pbd::session_runtime::practice_steps::practice_dummy_all_zero()
{
	if (practice.training_mode != pbd::practice::training_mode::defense)
		return false;
	std::array<bool, 8> playable{};
	std::array<u32, 8> frequencies{};
	for (u32 i = 0; i < playable.size(); ++i)
	{
		playable[i] = practice_slot_playable(practice.dummy.slots[i]);
		frequencies[i] = practice.dummy.slots[i].frequency;
	}
	return pbd::practice::every_action_at_zero(playable, frequencies);
}

u64 pbd::session_runtime::practice_steps::practice_dummy_digest(const std::vector<u16>& frames)
{
	u64 hash = 1469598103934665603ull;
	for (const u16 word : frames)
	{
		hash ^= word & 0xff;
		hash *= 1099511628211ull;
		hash ^= word >> 8;
		hash *= 1099511628211ull;
	}
	return hash;
}

void pbd::session_runtime::practice_steps::practice_dummy_log(std::string text)
{
	practice_values{practice}.practice_dummy_log(text);
}

void pbd::session_runtime::practice_steps::practice_dummy_publish()
{
	if (!engine.live_stats || !practice.dummy.enabled)
		return;
	const u32 shown_slot = practice.dummy.state == dummy_state::playing && practice.dummy.have_play_slot ?
	                           practice.dummy.play_slot :
	                           practice.dummy.slot_index;
	const auto& slot = practice.dummy.slots[shown_slot];
	const u32 frames = practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::confirm ?
	                       static_cast<u32>(practice.dummy.pending.words.size()) :
	                   practice.dummy.state == dummy_state::playing ? practice.dummy.play_pos :
	                                                                  static_cast<u32>(practice_slot_frames(slot).size());
	engine.live_pub.practice_dummy(engine.session.in_match, static_cast<u32>(practice.dummy.state), shown_slot, frames,
		practice.dummy.choice,
		practice.dummy.menu_row, slot.frequency, slot.interval, practice_dummy_saved());
}

u32 pbd::session_runtime::practice_steps::practice_dummy_random()
{
	return practice_values{practice}.practice_dummy_random();
}

// Samples both fighters' screen sides once per Practice boundary on the owner thread, with the game's input sides
// beside them.
void pbd::session_runtime::practice_steps::practice_read_sides()
{
	const u64 generation = static_cast<u64>(Emu.GetEmulationIdentifier());
	pbd::fighter_side::screen_sides sides;
	if (pbd::fighter_side::read(ppu, generation, sides))
		practice.sides = sides;
	else
		practice.sides.reset();
	pbd::fighter_side::input_sides input;
	if (pbd::fighter_side::read_input(generation, input))
		practice.input_sides = input;
	else
		practice.input_sides.reset();
	std::optional<std::array<bool, 2>> known;
	if (practice.input_sides)
		known = practice.input_sides->on_right;
	else if (practice.sides)
		known = practice.sides->on_right;
	if (known)
		for (u32 fighter = 0; fighter < 2; ++fighter)
			practice.last_sides[fighter] = (*known)[fighter] ? pbd::practice::movement::screen_side::right : pbd::practice::movement::screen_side::left;
}

// practice_reset_sides: what the camera and screen-side rule read after a wall restart. Read-only.
void pbd::session_runtime::practice_steps::practice_sides_row(u32 index, u32 after, const char* at,
	const pbd::game_lifecycle::sides_sample& sample, bool provisional)
{
	const auto real = [](u32 bits)
	{
		const float value = std::bit_cast<float>(bits);
		return std::isfinite(value) ? fmt::format("%.1f", static_cast<double>(value)) : std::string("null");
	};
	std::string fighters;
	for (u32 side = 0; side < 2; ++side)
	{
		const auto& fighter = sample.fighters[side];
		fighters += fmt::format("%s{\"bone\":[%s,%s],\"position\":[%s,%s],\"projected\":%d,\"right\":%u,\"move\":%u}", side ? "," : "",
			real(fighter.bone_x), real(fighter.bone_z), real(fighter.x), real(fighter.z), static_cast<s32>(fighter.projected),
			fighter.right, fighter.move);
	}
	const std::string sides = after && practice.sides ?
	                              fmt::format("[%s,%s]", json_bool(practice.sides->on_right[0]), json_bool(practice.sides->on_right[1])) :
	                              std::string("null");
	const std::string input_sides = after && practice.input_sides ?
	                                    fmt::format("[%s,%s]", json_bool(practice.input_sides->on_right[0]), json_bool(practice.input_sides->on_right[1])) :
	                                    std::string("null");
	practice_dummy_log(fmt::format("{\"type\":\"practice_reset_sides\",\"request_id\":%u,\"boundary\":%u,\"after\":%u,\"at\":\"%s\",\"target\":%u,\"provisional\":%s,\"fighters\":[%s],\"on_right\":%s,\"input_on_right\":%s,\"camera\":{\"mode\":%u,\"yaw\":%u,\"frames\":%u,\"eye\":[%s,%s,%s],\"target\":[%s,%s,%s]},\"flip\":[%u,%u]}\n",
		practice.restart.sides_request, index, after, at, practice.restart.sides_target, json_bool(provisional), fighters, sides, input_sides,
		sample.camera_mode, sample.camera_yaw, sample.camera_frames, real(sample.eye[0]), real(sample.eye[1]), real(sample.eye[2]),
		real(sample.target[0]), real(sample.target[1]), real(sample.target[2]), sample.flip_flag, sample.flip_mode));
}

// Called after practice_read_sides at every Practice boundary. The restart's own boundary is passed over (no frame has
// run since the reset); after it, only boundaries whose frame really ran are logged.
void pbd::session_runtime::practice_steps::practice_sides_follow(u32 index)
{
	if (!practice.restart.sides_request)
		return;
	if (!engine.session.in_match)
	{
		practice.restart.sides_request = 0;
		return;
	}
	if (!practice.restart.sides_armed)
	{
		practice.restart.sides_armed = true;
		return;
	}
	if (!practice.frame_advanced)
		return;
	practice_sides_row(index, ++practice.restart.sides_logged, "boundary", pbd::game_lifecycle::read_sides(), practice.restart.sides_provisional);
	if (practice.restart.sides_logged >= engine.practice_sides_rows)
		practice.restart.sides_request = 0;
}

// Fighter 0 is P1, fighter 1 is P2 (the dummy). The side the game converts that fighter's next directions with; the camera
// projection stands in only when that side could not be read.
std::optional<pbd::practice::movement::screen_side> pbd::session_runtime::practice_state::side_of(u32 fighter) const
{
	const bool* right = input_sides ? &input_sides->on_right[fighter] :
	                    sides       ? &sides->on_right[fighter] :
	                                  nullptr;
	if (!right)
		return std::nullopt;
	return *right ? pbd::practice::movement::screen_side::right : pbd::practice::movement::screen_side::left;
}

// practice-inputs.jsonl: each port's consumed word when it changes, only for frames that ran.
void pbd::session_runtime::practice_steps::practice_capture_inputs()
{
	auto& capture = practice.inputs;
	if (!capture.active())
		return;
	for (u32 port = 0; port < 2; ++port)
	{
		const u16 word = practice.history_words[port];
		if (capture.last[port] == word)
			continue;
		capture.last[port] = word;
		capture.append(pbd::practice::movement::input_row(practice.input_frame, practice.history_index, port + 1, word,
			practice.history_sides[port], port ? pbd::practice::movement::screen_side::right : pbd::practice::movement::screen_side::left));
	}
	// A held direction can leave the last burst buffered indefinitely because it produces no further rows.
	// Persist it once per second of advancing gameplay, including when a bounded capture later closes the process.
	if (practice.input_frame % 60 == 0)
		capture.flush();
}

// A Restart or a return to the remembered moment starts a new stretch of the capture; the next frame writes both
// ports' words again so each stretch reads on its own.
void pbd::session_runtime::practice_steps::practice_capture_mark(const char* kind, u32 index)
{
	practice_values{practice}.practice_capture_mark(kind, index);
}

// Rebuilds the loop for the current choice; a loop that changes starts again from its first pass.
void pbd::session_runtime::practice_steps::practice_movement_refresh()
{
	// Offense plays its Movement Technique on its own, or with a plain input as
	// Action After a Hit or Block, that input once after the counted contact; Defense plays its movement between actions.
	const bool offense = practice.training_mode == pbd::practice::training_mode::offense;
	practice.movement.input_sequence = offense && practice.offense.after == pbd::practice::after_contact::movement ?
	                                       pbd::practice::movement::reaction_sequence(practice.offense.reaction_input) :
	                                   offense ? pbd::practice::movement::technique_sequence(practice_active_movement(), practice.offense.wavedash_speed) :
	                                             pbd::practice::movement::generate(practice_active_movement(), practice.movement.wavedash_speed);
	practice.movement.pos = 0;
	practice.dummy.move_gate = 0;
	practice.movement.started = false;
}

// Reads a slot's move from the loaded move list as a take; a slot from an older save that holds several moves picks one
// at random each time. A move that cannot be read leaves the one before.
void pbd::session_runtime::practice_steps::practice_pick_slot_move(u32 slot_index)
{
	if (slot_index >= practice.dummy.slots.size())
		return;
	auto& slot = practice.dummy.slots[slot_index];
	if (slot.moves.empty())
	{
		slot.move_sequence.clear();
		return;
	}
	u32 rng = practice_dummy_random();
	if (auto words = pbd::practice::dummy_move::move_words(practice.move_bank.get(), slot.moves, rng))
		slot.move_sequence = std::move(*words);
}

// Reads every slot's next move again once another move list is loaded (a new dummy character or costume, a new
// emulation), so the slots play moves of the dummy in the fight.
void pbd::session_runtime::practice_steps::practice_slot_moves_refresh()
{
	const auto epoch = pbd::practice::dummy_move::catalog_epoch(practice.move_bank.get());
	if (!epoch || *epoch == practice.menu.slot_moves_epoch)
		return;
	practice.menu.slot_moves_epoch = *epoch;
	for (u32 i = 0; i < practice.dummy.slots.size(); ++i)
	{
		practice.dummy.slots[i].move_sequence.clear();
		practice_pick_slot_move(i);
	}
}

// Held Practice menus and release waits leave selection input neutral.
u16 pbd::session_runtime::practice_steps::practice_select_word(u16 raw)
{
	const bool held = practice.menu.open || practice.dummy.state == dummy_state::confirm ||
	                  practice.dummy.ignore_until_release || playback.takeover.ignore_pad_until_release ||
	                  practice.restart.reset_request.has_value();
	if (held)
		return 0;
	return raw;
}

// The saved game options' restore holds the game's pause as Practice's own while it waits for the pause and the native call.
bool pbd::session_runtime::practice_steps::practice_memory_pause()
{
	const auto* memory = practice_memory;
	return memory && memory->restore && memory->restore_requested;
}

// Practice's memory at a fresh boundary: a new fight brings its dummy's saved rows and slots and the saved game options, and
// changes are looked for every save_interval boundaries. The tables that name a dummy's base character are read at the select.
void pbd::session_runtime::practice_control_steps::memory_boundary()
{
	auto* memory = practice_memory;
	if (!memory)
		return;
	u32 scene = 0;
	recording_set_poll();
	if (!memory->tables && read_word(pbd::supported_game::scene_address, scene) && scene == 3)
		memory->tables = pbd::hidden_selection::read_native_tables();
	if (practice.view.fight_live && memory->applied_match != engine.session.matches && practice.dummy.state == dummy_state::idle)
		memory_fight();
	memory_restore();
	if (index >= memory->next_check || index + practice_store::save_interval < memory->next_check)
	{
		memory->next_check = index + practice_store::save_interval;
		memory_save();
	}
}

// A fight's first live boundary. Restore Defaults' values are taken before anything is restored,
// a new dummy brings its own rows and slots, and saved game options that differ are restored through a silent pause.
void pbd::session_runtime::practice_control_steps::memory_fight()
{
	auto& memory = *practice_memory;
	if (!practice.menu.game_defaults)
		practice.menu.game_defaults = practice_game_values();
	const auto native = pbd::practice::native::inspect(true);
	const bool human_right = native.practice && native.initiating == game_address::actor(1);
	u32 dummy_row = 0;
	const bool read = read_word(human_right ? game_address::selected_rows[0] : game_address::selected_rows[1], dummy_row) &&
	                  dummy_row <= practice_store::max_character_row;
	const u32 character = read && memory.tables ? memory.tables->characters[dummy_row].character : ~0u;
	if (practice.dummy.enabled && character < practice_store::base_characters && memory.dummy != character)
		memory_dummy(character);
	const auto current = memory.saved.options && practice.menu.game_defaults ? practice_game_values() : std::nullopt;
	if (current && *current != *memory.saved.options)
	{
		memory.restore = pbd::practice::pack_game_options(*memory.saved.options);
		memory.restore_from = index;
		memory.restore_requested = memory.restore_queued = false;
	}
	// Set last: the previous dummy's save above must not read this fight's options as its own.
	memory.applied_match = engine.session.matches;
	practice_dummy_log(fmt::format("{\"type\":\"practice_memory_fight\",\"boundary\":%u,\"match\":%u,\"pick_read\":%s,"
								   "\"dummy\":%d,\"restore_options\":%s}\n",
		index, engine.session.matches, json_bool(read), memory.dummy ? static_cast<int>(*memory.dummy) : -1,
		json_bool(memory.restore.has_value())));
}

// Slots follow the dummy character: the live dummy's rows and slots are saved first, then the new dummy's come back (or the
// slots start empty), and an Offense reaction naming an empty slot becomes None.
void pbd::session_runtime::practice_control_steps::memory_dummy(u32 character)
{
	auto& memory = *practice_memory;
	memory.set_editor.reset();
	memory.load_set_requested.reset();
	if (memory.dummy)
		memory_save();
	const auto found = memory.library.find(character);
	const auto slots = found != memory.library.end() ? found->second : practice_store::empty_recordings(character);
	const auto saved = memory.saved.dummies.find(character);
	auto rows = saved != memory.saved.dummies.end() ? saved->second : practice_store::dummy_rows{};
	practice_store::drop_empty_reaction(rows.offense, slots);
	memory.sets.begin_character({slots, rows.defense});
	memory_apply(rows, slots);
	memory.dummy = character;
	practice_dummy_log(fmt::format("{\"type\":\"practice_memory_dummy\",\"boundary\":%u,\"character\":%u,"
								   "\"saved_slots\":%s,\"filled\":%u}\n",
		index, character, json_bool(found != memory.library.end()), practice_dummy_saved()));
}

void pbd::session_runtime::practice_control_steps::memory_apply(const practice_store::dummy_rows& rows, const practice_store::recordings& slots)
{
	practice.reactions.wakeup = rows.wakeup;
	practice.reactions.wakeup_control.reset();
	practice.reactions.recording_wakeup.reset();
	practice.reactions.wakeup_suspended = false;
	practice.reactions.throw_escape = rows.throw_escape;
	practice.reactions.throw_escape_control.reset();
	practice.move_bank.get().link.reactions = rows.reactions;
	// Only a technique is a Movement Technique; a plain input in a saved file (a sidestep, a crouch) is Neutral.
	practice.offense.movement = pbd::practice::movement::is_technique(rows.offense.movement) ? rows.offense.movement :
	                                                                                           pbd::practice::movement::preset::none;
	practice.offense.wavedash_speed = rows.offense.wavedash_speed;
	// Moves are the reaction exactly when moves are chosen: a Moves row without any reads as None, and moves set from the
	// launcher's picker make the row Moves.
	const auto& reaction = rows.offense.reaction;
	practice.offense.after = rows.reactions.enabled()                             ? pbd::practice::after_contact::moves :
	                         reaction.kind == pbd::practice::after_contact::moves ? pbd::practice::after_contact::none :
	                                                                                reaction.kind;
	practice.offense.reaction_slot = (std::min)(reaction.slot, pbd::practice::reaction_slots - 1);
	practice.offense.reaction_input = reaction.input;
	practice.offense.counted = rows.offense.counted;
	practice.offense.times = rows.offense.times;
	practice.offense.movement_off = false;
	practice.contact.watching = false;
	practice.contact.ready = false;
	practice.contact.reaction_count.reset();
	practice.movement.preset = rows.defense.movement;
	practice.movement.wavedash_speed = rows.defense.wavedash_speed;
	practice.movement.wavedash_end = rows.defense.wavedash_end;
	practice.movement.dash_end = rows.defense.dash_end;
	practice.interval = slots.interval;
	for (u32 i = 0; i < practice_store::slot_count; ++i)
	{
		auto& slot = practice.dummy.slots[i];
		const auto& saved = slots.slots[i];
		slot.frames.assign(saved.words.begin(), saved.words.end());
		slot.side.reset();
		slot.leading_neutral_frames = saved.leading_neutral;
		slot.trailing_neutral_frames = saved.trailing_neutral;
		slot.stop_chord_frames = saved.stop_chord;
		slot.trim_neutral = saved.trim;
		slot.enabled = saved.enabled;
		slot.name = saved.name;
		slot.frequency = saved.frequency;
		slot.interval = saved.interval;
		slot.moves = saved.moves;
		slot.move_sequence.clear();
	}
	practice.menu.slot_moves_epoch = ~0u;
	practice_movement_refresh();
}

pbd::practice_store::dummy_rows pbd::session_runtime::practice_control_steps::memory_rows()
{
	practice_store::dummy_rows rows;
	rows.wakeup = practice.reactions.wakeup;
	rows.throw_escape = practice.reactions.throw_escape;
	rows.reactions = practice.move_bank.get().link.reactions;
	rows.offense = {practice.offense.movement, practice.offense.wavedash_speed,
		{practice.offense.after, practice.offense.reaction_slot, practice.offense.reaction_input}, practice.offense.counted,
		practice.offense.times};
	rows.defense = {practice.movement.preset, practice.movement.wavedash_speed, practice.movement.wavedash_end, practice.movement.dash_end};
	return rows;
}

pbd::practice_store::recordings pbd::session_runtime::practice_control_steps::memory_slots(u32 character)
{
	auto out = practice_store::empty_recordings(character);
	out.interval = practice.interval;
	for (u32 i = 0; i < practice_store::slot_count; ++i)
	{
		const auto& slot = practice.dummy.slots[i];
		auto& saved = out.slots[i];
		saved.words = slot.frames;
		saved.leading_neutral = slot.leading_neutral_frames;
		saved.trailing_neutral = slot.trailing_neutral_frames;
		saved.stop_chord = slot.stop_chord_frames;
		saved.trim = slot.trim_neutral;
		saved.enabled = slot.enabled;
		saved.name = slot.name;
		saved.frequency = slot.frequency;
		saved.interval = slot.interval;
		saved.moves = slot.moves;
	}
	return out;
}

// Builds the profile and the live dummy's slots from the current settings and hands a change to the writer, which makes the text
// and writes it off this thread. The game's options count only once the fight's saved ones are back in place.
void pbd::session_runtime::practice_control_steps::memory_save()
{
	auto& memory = *practice_memory;
	auto profile = memory.saved;
	profile.mode = practice.training_mode == pbd::practice::training_mode::defense ? pbd::practice::training_mode::defense :
	                                                                                 pbd::practice::training_mode::offense;
	const auto& view = practice.view;
	profile.view = {view.command_history, view.attack_info, view.frame_data, view.control_hints, view.movement_streaks, view.training_overlay};
	profile.restart = practice_store::saved_restart(practice.restart.position);
	profile.dummy_back = practice.restart.variant.dummy_back;
	profile.switch_positions = practice.restart.variant.switched;
	profile.input_delay = practice.input_delay_frames;
	profile.guard = practice.reactions.guard.option;
	profile.counter_hit_random = practice.reactions.counter_hit.random;
	const auto values = memory.applied_match == engine.session.matches && !memory.restore ? practice_game_values() : std::nullopt;
	if (values)
		profile.options = *values;
	if (memory.dummy)
		profile.dummies[*memory.dummy] = memory_rows();
	std::optional<practice_store::recordings> slots;
	if (memory.dummy && practice.dummy.enabled)
		slots = memory_slots(*memory.dummy);
	memory.autosave(std::move(profile), std::move(slots), pbd::set_channel::utc_now());
}

// Restores the saved game options through the stock commit while the pause is Practice's; given up after restore_limit
// boundaries.
void pbd::session_runtime::practice_control_steps::memory_restore()
{
	auto& memory = *practice_memory;
	if (!memory.restore)
		return;
	if (index - memory.restore_from > practice_store::restore_limit || !engine.session.in_match)
	{
		memory_restore_done("not_run");
		return;
	}
	const bool calm = !practice.resume_settling() && !practice.restart.reset_request && practice.native.screen == 0 &&
	                  practice.native.pause_valid;
	if (!memory.restore_requested)
	{
		if (calm && !practice.menu.open && practice.dummy.state == dummy_state::idle && !practice.native.paused &&
			!practice.pause.requested && !practice.pause.resume_native)
		{
			memory.restore_requested = true;
			practice.pause.requested = true;
			practice.pause.injected = false;
		}
		return;
	}
	if (!memory.restore_queued)
	{
		if (calm && practice.native.paused && !practice.native.request)
		{
			queue_native(pbd::practice::native::operation::option_restore, *memory.restore);
			memory.restore_queued = true;
		}
		return;
	}
	if (!practice.native.request)
		memory_restore_done(nullptr);
}

void pbd::session_runtime::practice_control_steps::memory_restore_done(const char* reason)
{
	auto& memory = *practice_memory;
	const bool requested = memory.restore_requested;
	memory.restore.reset();
	memory.restore_requested = memory.restore_queued = false;
	// A menu the player opened meanwhile keeps the pause; otherwise the fight resumes through an ordinary START.
	if (requested && !practice.menu.open)
	{
		practice.pause.requested = false;
		if (practice.native.paused)
			resume_native();
	}
	practice_dummy_log(fmt::format("{\"type\":\"practice_memory_options\",\"boundary\":%u,\"outcome\":\"%s\"}\n", index,
		reason ? reason : "restored"));
}
