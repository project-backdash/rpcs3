// The dummy's Dummy Action slots, the take in progress, the movement and moves they play, and the dummy's log.
#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_takes.h"

u32 pbd::session_runtime::practice_dummy::saved() const
{
	u32 count = 0;
	for (const auto& slot : slots)
		count += !slot.frames.empty() || !slot.moves.empty();
	return count;
}

std::string pbd::session_runtime::dummy_slot_name(u32 slot)
{
	return fmt::format("Dummy Action %u", slot + 1);
}

std::string pbd::session_runtime::practice_dummy::record_name() const
{
	return dummy_slot_name(slot_index);
}

u32 pbd::session_runtime::practice_dummy::log_slot() const
{
	return slot_index + 1;
}

u32 pbd::session_runtime::practice_dummy::record_row() const
{
	return pbd::practice::practice_rows::first + slot_index;
}

pbd::session_runtime::practice_dummy_slot& pbd::session_runtime::practice_dummy::record_slot()
{
	return slots[slot_index];
}

std::span<const u16> pbd::session_runtime::practice_dummy::pending_body() const
{
	return pbd::practice::controls::take_body(pending.words, pending.chord);
}

// Measures the neutral ends of the take in progress, inside the stop chord's tail.
void pbd::session_runtime::practice_dummy::measure_pending()
{
	// A take that is neutral throughout has only a leading run. The two counts must fit beside the chord in a saved set.
	const auto body = pending_body();
	pending.leading = static_cast<u32>(pbd::practice::controls::leading_neutral_frames(body));
	pending.trailing = static_cast<u32>(pbd::practice::controls::trailing_neutral_frames(body.subspan(pending.leading)));
}

void pbd::session_runtime::practice_dummy::clear_pending()
{
	pending.words.clear();
	pending.leading = 0;
	pending.trailing = 0;
	pending.chord = 0;
}

bool pbd::session_runtime::practice_dummy::reacting() const
{
	return once && reaction;
}

u32 pbd::session_runtime::practice_dummy::random()
{
	u32 x = rng;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng = x ? x : 0x6d2b79f5u;
	return rng;
}

std::span<const u16> pbd::session_runtime::practice_dummy_slot::play_words() const
{
	if (!moves.empty())
		return std::span<const u16>(move_sequence);
	return pbd::practice::controls::playback_frames(pbd::practice::controls::take_body(frames, stop_chord_frames),
		leading_neutral_frames, trailing_neutral_frames, trim_neutral);
}

bool pbd::session_runtime::practice_dummy_slot::playable() const
{
	const auto words = play_words();
	// A freshly recorded take knows where the first press is. Older profiles may have incomplete trim counts.
	const auto first = moves.empty() && !trim_neutral ? leading_neutral_frames : 0u;
	return (first < words.size() && words[first]) || pbd::practice::controls::has_input(words);
}

pbd::json::object_writer pbd::session_runtime::practice_row(const char* type, u32 boundary)
{
	pbd::json::object_writer row;
	row.string("type", type).integer("boundary", boundary);
	return row;
}

void pbd::session_runtime::practice_dummy::log(std::string_view text)
{
	if (file)
		file.write(text.data(), text.size());
}

bool pbd::session_runtime::practice_control_steps::can_change_situation()
{
	// An unfinished recording belongs to one continuous situation; moving its anchor would splice two worlds into one take.
	return practice.native.pause_valid && run.in_match && practice.dummy.state != dummy_state::recording;
}

// Recorded actions play in Defense only; Offense playback is its Movement alone.
bool pbd::session_runtime::dummy_options::dummy_available() const
{
	if (training_mode != pbd::practice::training_mode::defense)
		return false;
	std::array<unsigned, pbd::practice::slot_count> weights{};
	for (u32 i = 0; i < weights.size(); ++i)
		if (dummy.slots[i].playable())
			weights[i] = dummy.slots[i].frequency;
	return pbd::practice::controls::playback_available(weights);
}

// Defense has recorded actions, but every one is at Frequency 0, so none is ever chosen.
bool pbd::session_runtime::dummy_options::dummy_all_zero() const
{
	if (training_mode != pbd::practice::training_mode::defense)
		return false;
	std::array<bool, pbd::practice::slot_count> playable{};
	std::array<u32, pbd::practice::slot_count> frequencies{};
	for (u32 i = 0; i < playable.size(); ++i)
	{
		playable[i] = dummy.slots[i].playable();
		frequencies[i] = dummy.slots[i].frequency;
	}
	return pbd::practice::every_action_at_zero(playable, frequencies);
}

// Rebuilds the loop for the current choice; a loop that changes starts again from its first pass.
void pbd::session_runtime::dummy_options::movement_refresh()
{
	// Offense plays its Movement Technique on its own, or with a plain input as
	// Action After a Hit or Block, that input once after the counted contact; Defense plays its movement between actions.
	const bool in_offense = training_mode == pbd::practice::training_mode::offense;
	movement.input_sequence = in_offense && offense.reaction.kind == pbd::practice::after_contact::movement ?
	                              pbd::practice::movement::reaction_sequence(offense.reaction.input) :
	                          in_offense ? pbd::practice::movement::technique_sequence(active_movement(), offense.wavedash_speed) :
	                                       pbd::practice::movement::generate(active_movement(), defense.wavedash_speed);
	dummy.restart_movement();
}

// Reads a slot's move from the loaded move list as a take; a slot from an older save that holds several moves picks one
// at random each time. A move that cannot be read leaves the one before.
void pbd::session_runtime::practice_dummy::pick_slot_move(u32 slot_index, pbd::practice::dummy_move::session_bank& move_bank)
{
	if (slot_index >= slots.size())
		return;
	auto& slot = slots[slot_index];
	if (slot.moves.empty())
	{
		slot.move_sequence.clear();
		return;
	}
	u32 rng = random();
	if (auto words = pbd::practice::dummy_move::move_words(move_bank.get(), slot.moves, rng))
		slot.move_sequence = std::move(*words);
}

// Reads every slot's next move again once another move list is loaded (a new dummy character or costume, a new
// emulation), so the slots play moves of the dummy in the fight.
void pbd::session_runtime::practice_dummy::slot_moves_refresh(
	pbd::practice::dummy_move::session_bank& move_bank, u32& loaded_epoch)
{
	const auto epoch = pbd::practice::dummy_move::catalog_epoch(move_bank.get());
	if (!epoch || *epoch == loaded_epoch)
		return;
	loaded_epoch = *epoch;
	for (u32 i = 0; i < slots.size(); ++i)
	{
		slots[i].move_sequence.clear();
		pick_slot_move(i, move_bank);
	}
}

// The movement of the training mode in view: Defense's Movement Between Actions, or Offense's Movement Technique.
pbd::practice::movement::preset pbd::session_runtime::dummy_options::active_movement() const
{
	return training_mode == pbd::practice::training_mode::offense ? offense.movement : defense.movement;
}

// The name of what the movement sequence plays: Offense's reaction input when Action After a Hit or Block is one, otherwise
// the training mode's movement.
const char* pbd::session_runtime::dummy_options::movement_label() const
{
	if (training_mode == pbd::practice::training_mode::offense && offense.reaction.kind == pbd::practice::after_contact::movement)
		return pbd::practice::movement::reaction_input_name(offense.reaction.input);
	return pbd::practice::movement::preset_name(active_movement());
}

// Offense's Action After a Hit or Block plays moves from the move list: its own contact watch
// and playback drive the dummy, and the recorded and movement reactions stand aside.
bool pbd::session_runtime::dummy_options::move_reactions_on() const
{
	return training_mode == pbd::practice::training_mode::offense && move_bank.get().reactions.enabled();
}

// Whether the movement plays with no action: a continuous one, or any one played once after a contact.
bool pbd::session_runtime::dummy_options::movement_alone() const
{
	return !movement.input_sequence.empty() && (dummy.once || pbd::practice::movement::plays_alone(movement.input_sequence));
}
