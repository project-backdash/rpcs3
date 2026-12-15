// Practice dummy slot selection, recording and per-frame playback input.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_cycle_steps.h"

bool pbd::session_runtime::practice_steps::practice_dummy_choose_slot()
{
	// Offense's reaction plays its one chosen slot, whatever Defense's play mode says, and never draws a random number.
	if (practice_dummy_reacting())
		return choose_reaction_slot();
	if (practice.training_mode != pbd::practice::training_mode::defense)
	{
		practice.dummy.have_play_slot = false;
		return false;
	}
	const auto available = [&](u32 i)
	{
		return practice_slot_playable(practice.dummy.slots[i]);
	};
	u32 chosen = practice.dummy.slot_index;
	if (practice.play_mode == 0)
	{
		if (!available(chosen))
		{
			practice.dummy.have_play_slot = false;
			return false;
		}
	}
	else if (practice.play_mode == 1)
	{
		const u32 start = practice.dummy.have_play_slot ? (practice.dummy.play_slot + 1) % 8 : chosen;
		bool found = false;
		for (u32 n = 0; n < 8; ++n)
			if (available((start + n) % 8))
			{
				chosen = (start + n) % 8;
				found = true;
				break;
			}
		if (!found)
		{
			practice.dummy.have_play_slot = false;
			return false;
		}
	}
	else
	{
		u32 total = 0;
		for (u32 i = 0; i < 8; ++i)
			if (available(i))
				total += practice.dummy.slots[i].frequency;
		if (!total)
		{
			practice.dummy.have_play_slot = false;
			return false;
		}
		u32 pick = practice_dummy_random() % total;
		for (u32 i = 0; i < 8; ++i)
		{
			if (!available(i))
				continue;
			if (pick < practice.dummy.slots[i].frequency)
			{
				chosen = i;
				break;
			}
			pick -= practice.dummy.slots[i].frequency;
		}
	}
	practice.dummy.play_slot = chosen;
	practice.dummy.play_pos = 0;
	practice.dummy.have_play_slot = true;
	// A slot with moves plays a move picked afresh each time it is chosen.
	practice_pick_slot_move(chosen);
	return true;
}

// Starts playback's cycle from the beginning, so the first action also starts from a dummy at rest.
void pbd::session_runtime::practice_steps::practice_dummy_begin_cycle()
{
	practice.dummy.play_pos = 0;
	practice.movement.pos = 0;
	practice.dummy.neutral_run = 0;
	practice.dummy.gate = 0;
	practice.dummy.gap_over = 0;
	practice.dummy.gap_hit = false;
	practice.dummy.moved = false;
	practice.dummy.move_gate = 0;
	practice.movement.started = false;
	practice.dummy.turn.reset();
	practice.dummy.flow = {};
	practice.dummy.flow_given = 0;
	practice.dummy.play_first = 0;
	practice.movement.pause.reset();
	// Offense's reaction goes straight to the ready gate: Defense's Shuffle gap is not its setting.
	practice.dummy.wait = practice.interval == 3 && !practice_dummy_reacting() ? 30 + practice_dummy_random() % 91 : 0;
	// A one-shot movement comes before every action, the first one included: a gap just long enough for its motion.
	if (!practice.dummy.wait && !practice_dummy_reacting() && practice.movement.input_sequence.once)
		practice.dummy.wait = static_cast<u32>(practice.movement.input_sequence.frames.size());
	practice.dummy.phase = practice.dummy.wait ? dummy_gap : dummy_ready;
}

// Starts playback's routine afresh. False when there is neither an action nor a movement to play.
bool pbd::session_runtime::practice_steps::practice_dummy_begin_routine()
{
	practice.dummy.have_play_slot = false;
	const bool reacting = practice_dummy_reacting();
	const bool action = (reacting || practice_dummy_available()) && practice_dummy_choose_slot();
	// A reaction whose slot cannot play has nothing else to play: the Movement is not part of it.
	if (!action && (reacting || !practice_movement_alone()))
		return false;
	practice_dummy_begin_cycle();
	if (!action)
	{
		practice.dummy.wait = practice.dummy.once ? pbd::practice::movement::after_contact_wait(practice.movement.input_sequence) : 1;
		practice.dummy.phase = dummy_gap;
	}
	return true;
}

bool pbd::session_runtime::practice_steps::practice_dummy_start_playback(u32 index)
{
	if (practice_move_reactions_on())
	{
		practice.show_notice("Set Action After a Hit or Block to None to play the dummy continuously", std::chrono::seconds(4));
		return false;
	}
	// Every recorded action at Frequency 0: say so, and play the movement alone if there is one.
	const bool all_zero = !practice_dummy_reacting() && practice_dummy_all_zero();
	if (all_zero)
	{
		practice.show_notice(practice_movement_alone() ? "Every Dummy Action is at Frequency 0\tOnly the movement plays; {l1}/{r1} raises a Frequency" :
														 "Every Dummy Action is at Frequency 0\t{l1}/{r1} on a Dummy Action raises its Frequency",
			std::chrono::seconds(4));
		practice_dummy_log(fmt::format("{\"type\":\"dummy_all_frequency_zero\",\"boundary\":%u,\"movement_alone\":%s}\n", index,
			json_bool(practice_movement_alone())));
		if (!practice_movement_alone())
			return false;
	}
	if (!practice_dummy_reacting() && !practice_dummy_available() && !practice_movement_alone())
	{
		// A one-shot movement has nothing to come before, so the dummy stays with the game's Dummy Action.
		const char* empty = practice.play_mode == 0 ? "That Dummy Action is empty" : "Record an action first";
		practice.show_notice(!practice.movement.input_sequence.empty() ?
								 fmt::format("%s\t%s plays only before an action", empty, practice_movement_label()) :
							 practice.play_mode == 0 ? "That Dummy Action is empty\tChoose a movement to play it alone" :
													   "Record an action first\tor choose a Movement Between Actions",
			std::chrono::seconds(4));
		return false;
	}
	practice.dummy.preview = false;
	if (!practice_dummy_begin_routine())
	{
		practice.dummy.state = dummy_state::idle;
		return false;
	}
	practice.dummy.state = dummy_state::playing;
	practice.dummy.plays++;
	practice_dummy_log(fmt::format("{\"type\":\"dummy_play_start\",\"boundary\":%u,\"slot\":%u,\"saved\":%u,\"rng\":%u,\"opening_gap\":%u,\"rest_reader\":%s,\"movement\":%u,\"mode\":%u,\"once\":%s}\n",
		index, practice.dummy.have_play_slot ? practice.dummy.play_slot + 1 : 0u, practice_dummy_saved(), practice.dummy.rng,
		practice.dummy.wait, json_bool(practice.dummy.rest.has_value()), static_cast<u32>(practice_active_movement()),
		static_cast<u32>(practice.training_mode), json_bool(practice.dummy.once)));
	return true;
}

// Starts Offense's own dummy routine when due; run by the controls and again after the contact watch so a reaction
// starts on the actionable frame.
void pbd::session_runtime::practice_steps::practice_offense_begin(u32 index)
{
	if (!(practice_offense_movement_on() || practice_offense_reacts()) || practice.dummy.state != dummy_state::idle ||
		!engine.session.in_match ||
		practice.menu.open || practice.native.screen != 0 || !practice.native.pause_valid || practice.native.paused ||
		practice.restart.reset_request || practice.pause.requested || practice.pause.resume_native)
		return;
	const bool after_contact = practice.offense.after != pbd::practice::after_contact::none;
	if (after_contact ? !practice.contact.ready : !pbd::practice::movement::plays_alone(practice.movement.input_sequence))
		return;
	practice.dummy.once = after_contact;
	practice.dummy.reaction = practice.offense.after == pbd::practice::after_contact::action;
	practice.contact.ready = false;
	if (!practice_dummy_start_playback(index))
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
	contact.reaction_count.reset();
	reactions.wakeup_control.reset();
	reactions.recording_wakeup.reset();
	reactions.wakeup_suspended = false;
	reactions.guard.restart();
	reactions.counter_hit.restart();
	reactions.throw_escape_control.reset();
	if (dummy.state == dummy_state::playing && dummy.once)
		dummy.state = dummy_state::idle;
	dummy.once = false;
	dummy.reaction = false;
	contact.watching = false;
	contact.ready = false;
	dummy.hit = false;
	// Words read before the restart never run after it.
	input_delay.clear();
}

void pbd::session_runtime::practice_state::clear_rewind_observations()
{
	history.reset();
	health_valid = false;
	view.fighters = {};
	combos = {};
	streak.reset();
	precision.reset();
	punish.reset();
	view.fight_live = false;
}

void pbd::session_runtime::practice_state::begin_rewind()
{
	clear_rewind_observations();
	dummy.play_pos = 0;
	dummy.wait = 0;
	movement.pos = 0;
	dummy.have_play_slot = false;
	dummy.neutral_run = 0;
}

void pbd::session_runtime::practice_state::finish_rewind()
{
	// Preview retains the pending take and begins immediately; kept recordings and host random/cycle counters survive the restore.
	pause.resume_native = false;
	pause.resume_injected = false;
	dummy.ignore_until_release = true;
	dummy.mask_ui = true;
	play_before.valid = false;
	record_word_valid = false;
}

void pbd::session_runtime::practice_steps::practice_restart_after_restore(u32 from)
{
	const u32 old_position = practice.dummy.play_pos;
	practice.begin_rewind();
	practice_capture_mark("rewind", from);
	practice.restart_contact();
	if (practice.dummy.state == dummy_state::playing && !practice.dummy.preview)
	{
		// Restart starts the configured selection afresh instead of advancing Cycle from the previous slot.
		if (!practice_dummy_begin_routine())
			practice.dummy.state = dummy_state::idle;
	}
	practice.finish_rewind();
	const u32 shown_slot = !practice.dummy.preview && practice.dummy.state == dummy_state::playing &&
	                               practice.dummy.have_play_slot ?
	                           practice.dummy.play_slot :
	                           practice.dummy.slot_index;
	practice_dummy_log(fmt::format("{\"type\":\"dummy_restart\",\"boundary\":%u,\"from\":%u,\"to\":%u,\"pass\":%u,\"state\":%u,\"preview\":%s,\"slot\":%u,\"position_before\":%u,\"position\":%u,\"wait\":%u,\"ignore\":true,\"pending_frames\":%u}\n",
		from, from, playback.takeover.keyframe.index, playback.takeover.restore_pass, static_cast<u32>(practice.dummy.state),
		json_bool(practice.dummy.preview), shown_slot + 1, old_position, practice.dummy.play_pos,
		practice.dummy.wait, static_cast<u32>(practice.dummy.pending.words.size())));
}

void pbd::session_runtime::practice_steps::practice_dummy_stop_playback(u32 index, const char* reason)
{
	const bool preview = practice.dummy.preview;
	practice.dummy.preview = false;
	practice.dummy.state = preview ? dummy_state::confirm : dummy_state::idle;
	practice.dummy.choice = 0;
	practice.dummy.have_play_slot = false;
	practice.dummy.play_pos = 0;
	practice.dummy.wait = 0;
	practice.movement.pos = 0;
	practice.dummy.once = false;
	practice.play_before.valid = false;
	practice.dummy.ignore_until_release = true;
	practice.dummy.mask_ui = true;
	if (preview)
		pbd::practice::input_claim().store(true, std::memory_order_release);
	practice_dummy_log(fmt::format("{\"type\":\"%s\",\"boundary\":%u,\"reason\":\"%s\"}\n", preview ? "dummy_preview_end" : "dummy_play_stop", index, reason));
}

void pbd::session_runtime::practice_steps::practice_dummy_start_record(u32 index)
{
	practice.dummy.preview = false;
	practice_clear_pending();
	practice.dummy.state = dummy_state::recording;
	// Set with the take's first kept word (for the logs; every word carries its own side).
	practice.dummy.pending.side.reset();
	practice.dummy.choice = 0;
	practice.dummy.recordings++;
	practice.dummy.mask_ui = true;
	practice.dummy.ignore_until_release = true;
	practice_dummy_log(fmt::format("{\"type\":\"dummy_record_start\",\"boundary\":%u,\"slot\":%u,\"cap_frames\":1800}\n",
		index, practice_record_log_slot()));
}

// Record from a slot: back in the fight with the dummy under the player's control, waiting for SELECT+Circle.
// Any playback ends here; the take itself starts from an empty buffer.
void pbd::session_runtime::practice_steps::practice_dummy_arm(u32 index)
{
	practice.dummy.preview = false;
	practice_clear_pending();
	practice.dummy.have_play_slot = false;
	practice.dummy.play_pos = 0;
	practice.dummy.wait = 0;
	practice.movement.pos = 0;
	practice.play_before.valid = false;
	practice.dummy.once = false;
	practice.dummy.state = dummy_state::ready;
	practice.dummy.choice = 0;
	practice.dummy.mask_ui = true;
	practice.dummy.ignore_until_release = true;
	practice_dummy_log(fmt::format("{\"type\":\"dummy_record_ready\",\"boundary\":%u,\"slot\":%u}\n",
		index, practice_record_log_slot()));
}

// chord_tail: the frames the SELECT+Circle stop's early Circle reached (record_stop); 0 for any other stop.
void pbd::session_runtime::practice_steps::practice_dummy_stop_record(u32 index, const char* reason, u32 chord_tail)
{
	practice.dummy.pending.chord = (std::min)(chord_tail, static_cast<u32>(practice.dummy.pending.words.size()));
	practice_measure_pending();
	practice.dummy.state = dummy_state::confirm;
	practice.dummy.choice = 0;
	practice.dummy.mask_ui = true;
	practice.dummy.ignore_until_release = true;
	practice_dummy_log(fmt::format("{\"type\":\"dummy_record_stop\",\"boundary\":%u,\"slot\":%u,\"reason\":\"%s\",\"frames\":%u,\"stop_chord_frames\":%u,\"digest\":\"%016x\"}\n",
		index, practice_record_log_slot(), reason, static_cast<u32>(practice.dummy.pending.words.size()), practice.dummy.pending.chord,
		practice_dummy_digest(practice.dummy.pending.words)));
}

void pbd::session_runtime::practice_steps::practice_dummy_accept(u32 index, bool autoplay)
{
	auto& slot = practice_record_slot();
	// A failed native read can lead straight to Keep, without passing the ordinary Stop path.
	practice_measure_pending();
	// A kept take is the slot's action again: moves chosen for it from the move list give way to it.
	slot.enabled = true;
	slot.moves.clear();
	slot.move_sequence.clear();
	slot.frames.assign(practice.dummy.pending.words.begin(), practice.dummy.pending.words.end());
	slot.side = practice.dummy.pending.side;
	slot.leading_neutral_frames = practice.dummy.pending.leading;
	slot.trailing_neutral_frames = practice.dummy.pending.trailing;
	slot.stop_chord_frames = practice.dummy.pending.chord;
	practice_clear_pending();
	practice_dummy_log(fmt::format("{\"type\":\"dummy_record_accept\",\"boundary\":%u,\"slot\":%u,\"frames\":%u,\"playback_frames\":%u,\"leading_neutral_frames\":%u,\"trailing_neutral_frames\":%u,\"stop_chord_frames\":%u,\"trim\":%s,\"playable\":%s,\"frequency\":%u,\"interval\":%u}\n",
		index, practice_record_log_slot(), static_cast<u32>(slot.frames.size()), static_cast<u32>(practice_slot_frames(slot).size()),
		slot.leading_neutral_frames, slot.trailing_neutral_frames, slot.stop_chord_frames, json_bool(slot.trim_neutral),
		json_bool(pbd::practice::controls::has_input(practice_slot_frames(slot))), slot.frequency, slot.interval));
	practice_save_input_sequence(slot, practice_record_log_slot(), practice_record_name(), index);
	if (autoplay)
		practice_dummy_start_playback(index);
}

u16 pbd::session_runtime::practice_steps::practice_dummy_word(u32 index)
{
	if (const auto result = dummy_word_without_cycle(index))
		return *result;
	return dummy_cycle_steps{*this, index}.run();
}

std::optional<u16> pbd::session_runtime::practice_steps::dummy_word_without_cycle(u32 index)
{
	practice.record_word_valid = false;
	practice.play_before.valid = false;
	// The final port latch withholds input during a restored chord's release; that neutral frame cannot consume a recorded word.
	if (!practice.dummy.enabled || playback.takeover.ignore_pad_until_release || practice.native.paused ||
		practice.dummy.ignore_until_release || practice.dummy.mask_ui || engine.game_overlay.claim)
	{
		practice.reactions.wakeup_control.reset();
		practice.reactions.wakeup_suspended = true;
		practice.reactions.throw_escape_control.reset();
		if (practice.dummy.enabled)
			if (const auto floor = pbd::practice::native::read_wakeup(); floor && !floor->standing)
			{
				// Releasing a restored chord cannot let the stock dummy get up or consume a queued floor attack.
				practice.reactions.wakeup_control.arm(pbd::practice::wakeup_option::stay_down);
				practice.reactions.wakeup_control.sample(*floor);
			}
		return 0;
	}
	if (std::exchange(practice.reactions.wakeup_suspended, false))
		practice.reactions.wakeup_control.reset();
	// Ready to record drives the dummy exactly as recording does; only recording keeps the words.
	if (practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::ready)
	{
		practice.reactions.wakeup_control.reset();
		practice.reactions.throw_escape_control.reset();
#ifdef PBD_DIAGNOSTIC_BUILD
		u16 word = practice.dummy.test.started && !practice.dummy.test.stopped ?
		               practice.dummy.test.word :
		               practice.dummy.pad;
#else
		u16 word = practice.dummy.pad;
#endif
		word &= static_cast<u16>(~(session_start_bit | session_select_bit));
		// The live controller drives P2 here, so SELECT is the same modifier as on P1: nothing under it reaches the take.
		word = practice.record_select.filter(word, (practice.dummy.pad & session_select_bit) != 0, practice.dummy.pad);
		// A stick click with an action records that action's attacks; the clicks themselves are never part of a take.
		word = pbd::practice::controls::map_attacks(word, practice.button_map);
		word &= static_cast<u16>(~pbd::controllers::settings::stick_clicks);
		// Input conversion precedes gameplay; only the next boundary's counter can confirm this word consumed a frame.
		// The side the game reads it with is kept beside it, so the take stores what the player meant (toward / away).
		practice.record_word = word;
		practice.record_side = practice_dummy_side();
		practice.record_word_valid = practice.dummy.state == dummy_state::recording && practice.native.pause_valid && practice.boundary_counter_valid;
		return word;
	}
	if (const auto word = dummy_throw_escape(index))
		return *word;
	if (const auto word = dummy_wakeup_word(index))
		return *word;
	if (practice.dummy.state != dummy_state::playing)
		return 0;
	practice.play_before = {true, practice.dummy.preview, practice.dummy.have_play_slot,
		practice.dummy.play_slot, practice.dummy.play_pos, practice.dummy.wait, practice.dummy.rng, practice.dummy.cycles,
		practice.movement.pos, practice.dummy.phase, practice.dummy.gate,
		practice.dummy.gap_over, practice.dummy.neutral_run, practice.dummy.caps, practice.dummy.facing.caps,
		practice.dummy.move_gate, practice.dummy.moved, practice.movement.started, practice.dummy.facing.proven,
		practice.dummy.turn.frames, practice.dummy.flow_given, practice.dummy.play_first, practice.dummy.flow};
	if (practice.dummy.preview)
	{
		const auto input_sequence = practice_pending_frames();
		if (practice.dummy.play_pos < input_sequence.size())
		{
			// The take is relative: each word becomes the pad directions the game reads as that input on the dummy's side now.
			const u16 recorded_word = input_sequence[practice.dummy.play_pos++];
			const auto side = practice_dummy_side();
			const u16 word = pbd::practice::movement::play_word(recorded_word, side);
			if (practice.dummy.play_pos == 1)
				practice_dummy_log(fmt::format("{\"type\":\"dummy_preview_sample\",\"boundary\":%u,\"slot\":%u,\"word\":%u,\"frame\":0,\"pass\":%u,\"recorded_side\":\"%s\",\"side\":\"%s\",\"side_read\":%s}\n",
					index, practice_record_log_slot(), word, playback.takeover.restore_pass, pbd::practice::movement::side_text(practice.dummy.pending.side),
					pbd::practice::movement::side_text(side), json_bool(practice.side_of(1).has_value())));
			return word;
		}
		practice_dummy_stop_playback(index, "complete");
		return 0;
	}
	return std::nullopt;
}

// Offense's reaction is over: the dummy goes back to the game's Dummy Action (practice_dummy_route restores it for
// this frame) and the contact watch, with a fresh count, resumes. No interval and no next action follow.
void pbd::session_runtime::dummy_word_steps::end_reaction(const char* reason)
{
	practice.dummy.state = dummy_state::idle;
	practice.dummy.once = false;
	practice.dummy.reaction = false;
	practice.dummy.have_play_slot = false;
	practice.dummy.play_pos = 0;
	practice.dummy.wait = 0;
	practice.dummy.cycles++;
	practice_dummy_log(fmt::format("{\"type\":\"dummy_play_stop\",\"boundary\":%u,\"reason\":\"%s\",\"slot\":%u}\n",
		index, reason, practice.dummy.play_slot + 1));
}

// The next cycle after an action, or after one skipped: the Action Interval counts from here. False when playback
// ends.
bool pbd::session_runtime::dummy_word_steps::next_cycle()
{
	const u32 interval = practice.interval == 0 ? 6 : practice.interval == 1 ? 60 :
	                                              practice.interval == 2     ? 120 :
	                                                                           30 + practice_dummy_random() % 91;
	practice.dummy.wait = interval;
	practice.dummy.cycles++;
	// With no action left to play a continuous movement carries on alone (the gap below does not end); with
	// Neutral or a one-shot there is nothing left and playback ends, leaving the dummy to the game's Dummy Action.
	if (!practice_dummy_choose_slot())
	{
		if (!practice_movement_alone())
		{
			practice.dummy.state = dummy_state::idle;
			return false;
		}
		practice.dummy.have_play_slot = false;
	}
	practice.movement.pos = 0;
	practice.dummy.gap_over = 0;
	practice.dummy.gap_hit = false;
	practice.dummy.gate = 0;
	practice.dummy.move_gate = 0;
	practice.movement.started = false;
	practice.dummy.phase = dummy_gap;
	practice_dummy_log(fmt::format("{\"type\":\"dummy_cycle\",\"boundary\":%u,\"cycle\":%u,\"next_slot\":%u,\"interval_frames\":%u,\"rng\":%u,\"movement\":%u}\n",
		index, practice.dummy.cycles, practice.dummy.have_play_slot ? practice.dummy.play_slot + 1 : 0u, interval,
		practice.dummy.rng, static_cast<u32>(practice_active_movement())));
	return true;
}
