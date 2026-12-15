#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "pbd_dummy_move_runtime.h"

namespace movement = pbd::practice::movement;

void pbd::session_runtime::practice_steps::practice_watch_contact(u32 index)
{
	namespace movement = pbd::practice::movement;
	const auto contacts = pbd::practice::dummy_move::take_contacts(practice.move_bank.get());
	const bool hit = std::exchange(practice.dummy.hit, false);
	practice_guard_frame(contacts, hit);
	if (hit && practice.dummy.enabled && practice.dummy.state != dummy_state::recording && practice.dummy.state != dummy_state::ready &&
		(!practice.reactions.wakeup_control.armed || practice.reactions.wakeup_control.active))
		practice.reactions.wakeup_control.arm(practice.reactions.wakeup,
			practice.reactions.wakeup == pbd::practice::wakeup_option::random ? practice_dummy_random() : 0);
	observe_dummy_playback_contact(index, hit);
	// The watch runs only while it can lead somewhere, in the fight, with the dummy left to Dummy Action.
	const bool watching = practice_offense_reacts() && practice.dummy.state == dummy_state::idle && engine.session.in_match;
	if (!watching)
	{
		practice.contact.watching = false;
		practice.contact.ready = false;
		return;
	}
	if (!practice.contact.watching)
	{
		// The watch starts from this boundary's reading, so reactions, restarts, round starts and setting changes all
		// clear the count.
		practice.contact.tracker = {};
		practice.contact.tracker.previous_rest = practice.dummy.rest;
		practice.contact.reaction_count.reset();
		practice.contact.watching = true;
		practice.contact.ready = false;
		return;
	}
	if (!practice.frame_advanced || practice.contact.ready)
		return;
	using event = movement::contact_tracker::event;
	practice.contact.reaction_count.applied(true, practice.offense.counted, practice.offense.times, contacts[0]);
	practice.contact.reaction_count.applied(false, practice.offense.counted, practice.offense.times, contacts[1]);
	// The game's free-next reading lets the reaction start on the first actionable frame; under the wake-up control the
	// rest reading still decides.
	const bool free_next = practice.boundary_counter_valid && !practice.reactions.wakeup_control.engaged &&
	                       pbd::practice::dummy_move::can_act_next(practice.move_bank.get(), practice.boundary_counter);
	const auto seen = practice.contact.tracker.observe(hit, practice.dummy.rest, practice.dummy.facing.verdict, contacts[0] || contacts[1], free_next);
	if (seen == event::contact)
		practice_dummy_log(fmt::format("{\"type\":\"dummy_contact\",\"boundary\":%u,\"hit\":%s,\"rest\":%s%s}\n", index, json_bool(hit),
			practice.dummy.rest ? json_bool(*practice.dummy.rest) : "null", practice_facing_json()));
	else if (seen == event::ready || seen == event::dropped)
	{
		practice.contact.ready = seen == event::ready && practice.contact.reaction_count.ready();
		if (seen == event::dropped)
			practice.contact.reaction_count.reset();
		practice_dummy_log(fmt::format("{\"type\":\"dummy_contact_%s\",\"boundary\":%u,\"frames\":%u,\"series_hit\":%s,\"counted\":%u,\"due\":%s,\"game_free\":%s,\"rest\":%s%s}\n",
			seen == event::ready ? "recovered" : "dropped", index, practice.contact.tracker.waited, json_bool(practice.contact.tracker.series_hit),
			practice.contact.reaction_count.seen, json_bool(practice.contact.ready), json_bool(free_next),
			practice.dummy.rest ? json_bool(*practice.dummy.rest) : "null", practice_facing_json()));
	}
}

bool pbd::session_runtime::practice_steps::practice_offense_reacts()
{
	if (practice_move_reactions_on())
		return false;
	if (!practice.dummy.enabled || practice.training_mode != pbd::practice::training_mode::offense || practice.offense.movement_off)
		return false;
	if (practice.offense.after == pbd::practice::after_contact::movement)
		return !practice.movement.input_sequence.empty();
	return practice.offense.after == pbd::practice::after_contact::action &&
	       practice.offense.reaction_slot < practice.dummy.slots.size() &&
	       practice_slot_playable(practice.dummy.slots[practice.offense.reaction_slot]);
}

bool pbd::session_runtime::practice_steps::practice_offense_movement_on()
{
	return practice.dummy.enabled && practice.training_mode == pbd::practice::training_mode::offense &&
	       !practice_move_reactions_on() && !practice.movement.input_sequence.empty() && !practice.offense.movement_off;
}

void pbd::session_runtime::practice_steps::observe_dummy_playback_contact(u32 index, bool hit)
{
	// During playback a hit pauses it and hands the dummy to the stock Dummy Action until it can act, so no input comes
	// out of a combo, and the movement loop restarts at its first pass.
	const bool playing = practice.dummy.state == dummy_state::playing && !practice.dummy.preview;
	if (!playing)
		practice.movement.pause.reset();
	else if (practice.frame_advanced)
	{
		const bool was_paused = practice.movement.pause.active;
		practice.movement.pause.observe(hit, practice.dummy.rest);
		if (!was_paused && practice.movement.pause.active)
			practice_dummy_log(fmt::format("{\"type\":\"dummy_game_getup\",\"boundary\":%u,\"cycle\":%u,\"phase\":%u,\"rest\":%s%s}\n",
				index, practice.dummy.cycles, practice.dummy.phase,
				practice.dummy.rest ? json_bool(*practice.dummy.rest) : "null", practice_facing_json()));
		if (was_paused && !practice.movement.pause.active)
			practice_dummy_log(fmt::format("{\"type\":\"dummy_movement_resume\",\"boundary\":%u,\"cycle\":%u,\"frames\":%u,\"seen_away\":%s,\"rest\":%s%s}\n",
				index, practice.dummy.cycles, practice.movement.pause.waited, json_bool(practice.movement.pause.left),
				practice.dummy.rest ? json_bool(*practice.dummy.rest) : "null", practice_facing_json()));
	}
	// A hit ends the action it lands in: the rest of the take would come out of the hit as a fragment of it.
	if (hit && playing && practice.dummy.phase == dummy_action)
	{
		practice_dummy_log(fmt::format("{\"type\":\"dummy_action_hit\",\"boundary\":%u,\"cycle\":%u,\"slot\":%u,\"position\":%u}\n",
			index, practice.dummy.cycles, practice.dummy.play_slot + 1, practice.dummy.play_pos));
		practice.dummy.phase = dummy_recover;
		practice.dummy.gate = 0;
		practice.dummy.moved = true;
		practice.dummy.play_pos = 0;
		practice.dummy.play_first = 0;
		practice.dummy.flow = {};
		practice.dummy.flow_given = 0;
	}
	if (hit && playing && practice.dummy.phase == dummy_gap)
	{
		if (practice.movement.started)
			practice_dummy_log(fmt::format("{\"type\":\"dummy_movement_hit\",\"boundary\":%u,\"cycle\":%u,\"position\":%u,\"rest\":%s%s}\n",
				index, practice.dummy.cycles, practice.movement.pos,
				practice.dummy.rest ? json_bool(*practice.dummy.rest) : "null", practice_facing_json()));
		if (!practice.dummy.rest)
			practice.dummy.gap_hit = true;
		practice.movement.pos = 0;
		practice.movement.started = false;
		practice.dummy.move_gate = 0;
		practice.dummy.turn.reset();
	}
}

bool pbd::session_runtime::practice_steps::choose_reaction_slot()
{
	const u32 slot = practice.offense.reaction_slot;
	if (slot >= practice.dummy.slots.size() || !practice_slot_playable(practice.dummy.slots[slot]))
	{
		practice.dummy.have_play_slot = false;
		return false;
	}
	practice.dummy.play_slot = slot;
	practice.dummy.play_pos = 0;
	practice.dummy.have_play_slot = true;
	practice_pick_slot_move(slot);
	return true;
}

std::optional<u16> pbd::session_runtime::practice_steps::dummy_throw_escape(u32 index)
{
	// Throw Escape takes priority while the dummy is held in an open escape window, for a few frames at most.
	if (practice.reactions.throw_escape == pbd::practice::throw_escape_option::none)
		practice.reactions.throw_escape_control.reset();
	else
	{
		auto& escape = practice.reactions.throw_escape_control;
		const auto held = pbd::practice::native::read_throw_escape();
		if (escape.fresh(held))
		{
			escape.begin(*held, pbd::practice::throw_escape_breaks(practice.reactions.throw_escape,
									practice.reactions.throw_escape == pbd::practice::throw_escape_option::random ? practice_dummy_random() : 0));
			practice_dummy_log(fmt::format("{\"type\":\"throw_escape\",\"boundary\":%u,\"move\":%u,\"wanted\":%u,\"breaks\":%s}\n",
				index, held->allocation, held->wanted, json_bool(escape.breaks)));
		}
		const bool owned = escape.owns();
		const auto word = escape.next(held);
		if (owned && !escape.owns() && held)
			practice_dummy_log(fmt::format("{\"type\":\"throw_escape_given\",\"boundary\":%u,\"given\":%u,\"presses\":%u}\n",
				index, held->given, escape.presses));
		if (word)
			return *word;
	}

	return std::nullopt;
}

std::optional<u16> pbd::session_runtime::practice_steps::dummy_wakeup_word(u32 index)
{
	if (const auto floor = pbd::practice::native::read_wakeup())
	{
		auto& control = practice.reactions.wakeup_control;
		if (floor->on_floor && !control.armed)
			control.arm(practice.reactions.wakeup, practice.reactions.wakeup == pbd::practice::wakeup_option::random ? practice_dummy_random() : 0);
		const bool was_active = control.active;
		auto word = control.sample(*floor);
		if (floor->on_floor && !control.armed)
		{
			control.arm(practice.reactions.wakeup, practice.reactions.wakeup == pbd::practice::wakeup_option::random ? practice_dummy_random() : 0);
			word = control.sample(*floor);
		}
		if (was_active != control.active)
			practice_dummy_log(fmt::format("{\"type\":\"practice_wakeup\",\"boundary\":%u,\"active\":%s,\"choice\":%u,\"floor_choice\":%u,\"move\":%u,\"position\":%u}\n",
				index, json_bool(control.active), static_cast<u32>(control.choice), static_cast<u32>(control.floor.plan.option),
				floor->allocation, static_cast<u32>(floor->position)));
		if (word)
			return pbd::practice::movement::play_word(*word, practice_dummy_side());
		if (control.armed && control.engaged)
			return 0;
	}
	else
		practice.reactions.wakeup_control.reset();

	return std::nullopt;
}

// While the controller records P2, P1 has no live player to request a get-up. Supply the ordinary Stand Up input;
// the Wake-up menu still describes P2, whose recorded words must remain untouched.
u16 pbd::session_runtime::practice_steps::practice_recording_wakeup()
{
	auto& control = practice.reactions.recording_wakeup;
	const bool recording = practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::ready;
	if (!recording || !practice.native.pause_valid || practice.native.paused || practice.dummy.mask_ui ||
		practice.dummy.ignore_until_release || playback.takeover.ignore_pad_until_release || engine.game_overlay.claim)
	{
		control.reset();
		return 0;
	}
	const auto floor = pbd::practice::native::read_wakeup(0);
	if (!floor)
	{
		control.reset();
		return 0;
	}
	if (floor->on_floor && !control.armed)
		control.arm(pbd::practice::wakeup_option::stand_up);
	auto word = control.sample(*floor);
	if (floor->on_floor && !control.armed)
	{
		control.arm(pbd::practice::wakeup_option::stand_up);
		word = control.sample(*floor);
	}
	return pbd::practice::movement::play_word(word.value_or(0), practice.side_of(0).value_or(pbd::practice::movement::screen_side::left));
}
