// Practice dummy slot selection, recording and per-frame playback input.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/practice/pbd_practice_dummy_journal.h"
#include "Emu/PBD/core/practice/pbd_practice_takes.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

namespace movement = pbd::practice::movement;

bool pbd::session_runtime::dummy_playback::dummy_choose_slot()
{
	// Offense's reaction plays its one chosen slot and never draws a random number.
	if (dummy.reacting())
		return choose_reaction_slot();
	if (training_mode != pbd::practice::training_mode::defense)
	{
		dummy.have_play_slot = false;
		return false;
	}
	// Defense picks at random among the filled slots, each weighted by its frequency.
	const auto available = [&](u32 i)
	{
		return dummy.slots[i].playable();
	};
	u32 total = 0;
	for (u32 i = 0; i < pbd::practice::slot_count; ++i)
		if (available(i))
			total += dummy.slots[i].frequency;
	if (!total)
	{
		dummy.have_play_slot = false;
		return false;
	}
	u32 pick = dummy.random() % total;
	u32 chosen = 0;
	for (u32 i = 0; i < pbd::practice::slot_count; ++i)
	{
		if (!available(i))
			continue;
		if (pick < dummy.slots[i].frequency)
		{
			chosen = i;
			break;
		}
		pick -= dummy.slots[i].frequency;
	}
	dummy.play_slot = chosen;
	dummy.play_pos = 0;
	dummy.have_play_slot = true;
	// A slot with moves plays a move picked afresh each time it is chosen.
	dummy.pick_slot_move(chosen, move_bank);
	return true;
}

// The Action Interval in frames. Only Shuffle draws a random number.
u32 pbd::session_runtime::dummy_playback::action_interval()
{
	const auto& range = practice_store::action_intervals[interval];
	if (range.shortest == range.longest)
		return range.shortest;
	return range.shortest + dummy.random() % (range.longest - range.shortest + 1);
}

// The movement starts again at its first pass, which waits there until the dummy is ready.
void pbd::session_runtime::practice_dummy::restart_movement()
{
	movement_pos = 0;
	movement_started = false;
	pass_waited = 0;
}

void pbd::session_runtime::practice_dummy::restart_gap()
{
	restart_movement();
	waited = 0;
	gap_over = 0;
	gap_hit = false;
}

// The action starts at the beginning of its take, or as the movement that runs into it planned.
void pbd::session_runtime::practice_dummy::restart_action(const pbd::practice::movement::flow_plan& plan)
{
	play_pos = plan.first;
	play_first = plan.first;
	flow = plan;
	flow_given = 0;
}

void pbd::session_runtime::practice_dummy::slot_changed(u32 slot_index)
{
	if (state == dummy_state::playing && have_play_slot && play_slot == slot_index)
		restart_action();
}

// Starts playback's cycle from the beginning, so the first action also starts from a dummy at rest.
void pbd::session_runtime::dummy_playback::dummy_begin_cycle()
{
	dummy.restart_gap();
	dummy.restart_action();
	dummy.neutral_run = 0;
	dummy.moved = false;
	dummy.turn.reset();
	movement.pause.reset();
	// Offense's reaction goes straight to the ready phase: Defense's Shuffle gap is not its setting.
	dummy.wait = interval == practice_store::shuffle_interval && !dummy.reacting() ? action_interval() : 0;
	// A one-shot movement comes before every action, the first one included: a gap just long enough for its motion.
	if (!dummy.wait && !dummy.reacting() && movement.input_sequence.once)
		dummy.wait = static_cast<u32>(movement.input_sequence.frames.size());
	dummy.phase = dummy.wait ? cycle_phase::gap : cycle_phase::ready;
}

// Starts playback's routine afresh. False when there is neither an action nor a movement to play.
bool pbd::session_runtime::dummy_playback::dummy_begin_routine()
{
	dummy.have_play_slot = false;
	const bool reacting = dummy.reacting();
	const bool action = (reacting || dummy_available()) && dummy_choose_slot();
	// A reaction whose slot cannot play has nothing else to play: the Movement is not part of it.
	if (!action && (reacting || !movement_alone()))
		return false;
	dummy_begin_cycle();
	if (!action)
	{
		dummy.wait = dummy.once ? pbd::practice::movement::after_contact_wait(movement.input_sequence) : 1;
		dummy.phase = cycle_phase::gap;
	}
	return true;
}

bool pbd::session_runtime::dummy_playback::dummy_start_playback(u32 index)
{
	if (move_reactions_on())
	{
		view.show_notice("Set Action After a Hit or Block to None to play the dummy continuously", std::chrono::seconds(4));
		return false;
	}
	// Every recorded action at Frequency 0: say so, and play the movement alone if there is one.
	const bool all_zero = !dummy.reacting() && dummy_all_zero();
	if (all_zero)
	{
		view.show_notice(movement_alone() ? "Every Dummy Action is at Frequency 0\tOnly the movement plays; {l1}/{r1} raises a Frequency" :
												"Every Dummy Action is at Frequency 0\t{l1}/{r1} on a Dummy Action raises its Frequency",
			std::chrono::seconds(4));
		dummy.log(dummy_journal::all_at_frequency_zero(index, movement_alone()));
		if (!movement_alone())
			return false;
	}
	if (!dummy.reacting() && !dummy_available() && !movement_alone())
	{
		// A one-shot movement has nothing to come before, so the dummy stays with the game's Dummy Action.
		view.show_notice(!movement.input_sequence.empty() ?
								 fmt::format("Record an action first\t%s plays only before an action", movement_label()) :
								 "Record an action first\tor choose a Movement Between Actions",
			std::chrono::seconds(4));
		return false;
	}
	if (!dummy_begin_routine())
	{
		dummy.state = dummy_state::idle;
		return false;
	}
	dummy.state = dummy_state::playing;
	dummy.plays++;
	dummy.log(dummy_journal::play_started(dummy, index, active_movement(), training_mode));
	return true;
}

// Starts Offense's own dummy routine when due; run by the controls and again after the contact watch so a reaction
// starts on the actionable frame.
void pbd::session_runtime::practice_steps::offense_begin(u32 index)
{
	if (!(options().offense_movement_on() || options().offense_reacts()) || practice.dummy.state != dummy_state::idle ||
		!run.in_match ||
		practice.menu.open || practice.native.screen != screen_none || !practice.native.pause_valid || practice.native.paused ||
		practice.restart.reset_request || practice.pause.requested || practice.pause.resume_native)
		return;
	const bool after_contact = practice.offense.reaction.kind != pbd::practice::after_contact::none;
	if (after_contact ? !practice.contact.ready : !pbd::practice::movement::plays_alone(practice.movement.input_sequence))
		return;
	practice.dummy.once = after_contact;
	practice.dummy.reaction = practice.offense.reaction.kind == pbd::practice::after_contact::action;
	practice.contact.ready = false;
	if (!playback().dummy_start_playback(index))
	{
		practice.dummy.once = false;
		return;
	}
	// While the watch ran none of our input reached the dummy (its port gave neutral), so the reaction's lead-in is
	// already clean and its take starts on the first frame the dummy can act, which the watch has just seen.
	if (after_contact)
		practice.dummy.neutral_run = (std::max)(practice.dummy.neutral_run, pbd::practice::movement::action_lead_neutral_frames);
}

// A Restart or a rewind ends a movement or Dummy Action played once after a contact (the contact belonged to the old
// situation) and starts the contact watch, and with it the count, again, as it does the guard choices and Counter Hit's Random.
void pbd::session_runtime::practice_state::restart_contact()
{
	pbd::practice::dummy_move::reset_on_restart(move_bank.get());
	contact.reset();
	reactions.stop();
	reactions.guard.restart();
	reactions.counter_hit.restart();
	if (dummy.state == dummy_state::playing && dummy.once)
		dummy.state = dummy_state::idle;
	dummy.once = false;
	dummy.reaction = false;
	dummy.hit = false;
	// Words read before the restart never run after it.
	input_delay.clear();
}

// Leaves nothing of what the dummy was playing, so the next routine starts from its beginning.
void pbd::session_runtime::practice_dummy::end_playback(dummy_state next)
{
	state = next;
	once = false;
	reaction = false;
	have_play_slot = false;
	play_pos = 0;
	wait = 0;
	movement_pos = 0;
}

void pbd::session_runtime::practice_state::clear_rewind_observations()
{
	found.history.reset();
	found.health_valid = false;
	view.fighters = {};
	found.combos = {};
	found.combo_impacts = {};
	found.streak.reset();
	found.punish.reset();
	found.punish_word.reset();
	view.indicators = {};
	view.fight_live = false;
}

void pbd::session_runtime::practice_state::begin_rewind()
{
	clear_rewind_observations();
	dummy.play_pos = 0;
	dummy.wait = 0;
	dummy.movement_pos = 0;
	dummy.have_play_slot = false;
	dummy.neutral_run = 0;
}

void pbd::session_runtime::practice_state::finish_rewind()
{
	// The recordings, the take in progress, the random state and the cycle count survive the restore.
	pause.resume_native = false;
	pause.resume_injected = false;
	dummy.ignore_until_release = true;
	dummy.mask_ui = true;
	chosen.clear();
}

void pbd::session_runtime::practice_steps::restart_after_restore(u32 from)
{
	const u32 old_position = practice.dummy.play_pos;
	practice.begin_rewind();
	capture().capture_mark("rewind", from);
	practice.restart_contact();
	if (practice.dummy.state == dummy_state::playing)
	{
		// Restart starts the routine afresh, with an action picked again.
		if (!playback().dummy_begin_routine())
			practice.dummy.state = dummy_state::idle;
	}
	practice.finish_rewind();
	practice.dummy.log(dummy_journal::restarted(practice.dummy, from, {run.remembered_tick, run.restores, old_position}));
}

void pbd::session_runtime::practice_dummy::stop_playback(u32 index, const char* reason, dummy_word_choice& chosen)
{
	end_playback(dummy_state::idle);
	choice = pbd::practice::take_keep;
	chosen.play_before.reset();
	ignore_until_release = true;
	mask_ui = true;
	log(dummy_journal::play_stopped(index, reason));
}

void pbd::session_runtime::practice_dummy::start_record(u32 index)
{
	clear_pending();
	state = dummy_state::recording;
	// Set with the take's first kept word (for the logs; every word carries its own side).
	pending.side.reset();
	choice = pbd::practice::take_keep;
	recordings++;
	mask_ui = true;
	ignore_until_release = true;
	log(dummy_journal::record_started(*this, index));
}

// Record from a slot: back in the fight with the dummy under the player's control, waiting for SELECT+Circle.
// Any playback ends here; the take itself starts from an empty buffer.
void pbd::session_runtime::practice_dummy::arm(u32 index, dummy_word_choice& chosen)
{
	end_playback(dummy_state::ready);
	clear_pending();
	chosen.play_before.reset();
	choice = pbd::practice::take_keep;
	mask_ui = true;
	ignore_until_release = true;
	log(dummy_journal::record_armed(*this, index));
}

// chord_tail: the frames the SELECT+Circle stop's early Circle reached (record_stop); 0 for any other stop.
void pbd::session_runtime::practice_dummy::stop_record(u32 index, const char* reason, u32 chord_tail)
{
	pending.chord = (std::min)(chord_tail, static_cast<u32>(pending.words.size()));
	measure_pending();
	state = dummy_state::confirm;
	choice = pbd::practice::take_keep;
	mask_ui = true;
	ignore_until_release = true;
	log(dummy_journal::record_stopped(*this, index, reason));
}

// The take in progress becomes its slot's action.
void pbd::session_runtime::practice_dummy::accept(const std::filesystem::path& directory, u32 index)
{
	auto& slot = record_slot();
	// A failed native read can lead straight to Keep, without passing the ordinary Stop path.
	measure_pending();
	// A kept take is the slot's action again: moves chosen for it from the move list give way to it.
	slot.moves.clear();
	slot.move_sequence.clear();
	slot.frames.assign(pending.words.begin(), pending.words.end());
	slot.side = pending.side;
	slot.leading_neutral_frames = pending.leading;
	slot.trailing_neutral_frames = pending.trailing;
	slot.stop_chord_frames = pending.chord;
	clear_pending();
	log(dummy_journal::record_accepted(slot, index, log_slot()));
	save_input_sequence(directory, slot, index);
}

// The dummy gets no input this frame, so a get-up or a throw escape under way is given up. On the floor it is held down: the
// game would let it get up, or play an attack queued for the floor.
void pbd::session_runtime::dummy_port::suspend_dummy_reactions()
{
	// Not reactions.stop(): the dummy's get-up is only put off, and recording_wakeup ends P1's.
	reactions.wakeup_control.reset();
	reactions.wakeup_suspended = true;
	reactions.throw_escape_control.reset();
	if (!dummy.enabled)
		return;
	if (const auto floor = pbd::practice::native::read_wakeup(); floor && !floor->standing)
	{
		reactions.wakeup_control.arm(pbd::practice::wakeup_option::stay_down);
		reactions.wakeup_control.sample(*floor);
	}
}

// The player's controller drives the dummy, for a take or before one: its word without the chords, kept for the take.
u16 pbd::session_runtime::dummy_port::player_dummy_word()
{
	// P1's own get-up (recording_wakeup) goes on, since its controller drives the dummy now.
	reactions.wakeup_control.reset();
	reactions.throw_escape_control.reset();
	u16 word = dummy.pad;
	word &= static_cast<u16>(~(pad_bits::start | pad_bits::select));
	// The live controller drives P2 here, so SELECT is the same modifier as on P1: nothing under it reaches the take.
	word = record_select.filter(word, (dummy.pad & pad_bits::select) != 0, dummy.pad);
	// A stick click with an action records that action's attacks; the clicks themselves are never part of a take.
	word = pbd::practice::controls::map_attacks(word, button_map);
	word &= static_cast<u16>(~pbd::controllers::settings::stick_clicks);
	// The word is read before its frame runs; only the next boundary's counter can confirm that it did.
	// The side the game reads it with is kept beside it, so the take stores what the player meant (toward / away).
	chosen.word = word;
	chosen.side = sides.dummy();
	chosen.recorded = dummy.state == dummy_state::recording && game.pause_valid && boundary_counter_valid;
	return word;
}

std::optional<u16> pbd::session_runtime::dummy_port::dummy_word_without_cycle(u32 index)
{
	chosen.clear();
	// The port gives the game nothing while a chord's buttons are released after a restart, so no recorded word may be used up.
	if (!dummy.enabled || ignore_pad_until_release || game.paused ||
		dummy.ignore_until_release || dummy.mask_ui || overlay.claim)
	{
		suspend_dummy_reactions();
		return 0;
	}
	if (std::exchange(reactions.wakeup_suspended, false))
	{
		// A dummy still falling takes the Wake-up row's choice again: its landing tech is offered only before the floor.
		const bool falling = reactions.wakeup_control.engaged && !reactions.wakeup_control.active;
		reactions.wakeup_control.reset();
		if (falling)
			arm_wakeup();
	}
	// Ready to record drives the dummy exactly as recording does; only recording keeps the words.
	if (dummy.state == dummy_state::recording || dummy.state == dummy_state::ready)
		return player_dummy_word();
	if (const auto word = dummy_throw_escape(index))
		return *word;
	if (const auto word = dummy_wakeup_word(index))
		return *word;
	if (dummy.state != dummy_state::playing)
		return 0;
	chosen.play_before.emplace(dummy);
	return std::nullopt;
}

// The routine is over by itself: the dummy goes back to the game's Dummy Action (route_dummy restores it for
// this frame) and, in Offense, the contact watch resumes with a fresh count. No interval and no next action follow.
void pbd::session_runtime::dummy_word_steps::end_routine(const char* reason)
{
	const u32 slot = dummy.have_play_slot ? dummy.play_slot + 1 : 0u;
	dummy.end_playback(dummy_state::idle);
	dummy.log(dummy_journal::routine_ended(index, reason, slot));
}

// The next cycle after an action, or after one skipped: the Action Interval counts from here. False when playback
// ends.
bool pbd::session_runtime::dummy_word_steps::next_cycle()
{
	const u32 frames = action_interval();
	dummy.wait = frames;
	dummy.cycles++;
	// With no action left to play a continuous movement carries on alone (the gap below does not end); with
	// Neutral or a one-shot there is nothing left and playback ends, leaving the dummy to the game's Dummy Action.
	if (!dummy_choose_slot())
	{
		if (!movement_alone())
		{
			end_routine("nothing_to_play");
			return false;
		}
	}
	dummy.restart_gap();
	dummy.phase = cycle_phase::gap;
	dummy.log(dummy_journal::cycle_started(dummy, index, frames, active_movement()));
	return true;
}
