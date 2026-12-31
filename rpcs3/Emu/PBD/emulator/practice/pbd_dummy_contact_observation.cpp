#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "pbd_dummy_move_runtime.h"

namespace movement = pbd::practice::movement;

namespace
{
	// A get-up's word for this frame. A reading that does not follow the one before it drops the get-up; with the fighter
	// still down it starts again.
	template <class Arm>
	std::optional<u16> sample_get_up(pbd::practice::wakeup_controller& control, const pbd::practice::wakeup_observation& floor, Arm arm)
	{
		if (floor.on_floor && !control.armed)
			arm();
		const auto word = control.sample(floor);
		if (!floor.on_floor || control.armed)
			return word;
		arm();
		return control.sample(floor);
	}
} // namespace

// The dummy's next get-up, as the Wake-up row sets it. Only Random draws a random number.
void pbd::session_runtime::dummy_escapes::arm_wakeup()
{
	const auto option = offense.wakeup;
	reactions.wakeup_control.arm(option, option == pbd::practice::wakeup_option::random ? dummy.random() : 0);
}

void pbd::session_runtime::contact_watch::watch_contact(u32 index)
{
	pbd::practice::dummy_move::note_crouch_reaction(move_bank.get());
	const auto contacts = pbd::practice::dummy_move::take_contacts(move_bank.get());
	const bool hit = std::exchange(dummy.hit, false);
	guard_frame(contacts, hit);
	const bool player_drives = dummy.state == dummy_state::recording || dummy.state == dummy_state::ready;
	if (hit && dummy.enabled && !player_drives &&
		(!escapes.reactions.wakeup_control.armed || escapes.reactions.wakeup_control.active))
		escapes.arm_wakeup();
	if (dummy.state == dummy_state::playing)
	{
		if (frame_advanced)
			update_hit_pause(index, hit);
		if (hit)
			interrupt_playback(index);
	}
	else
		movement.pause.reset();
	watch_for_reaction(index, contacts, hit);
}

// Offense's Action After a Hit or Block: counts the contacts, and says when a due reaction can start.
void pbd::session_runtime::contact_watch::watch_for_reaction(u32 index, const std::array<u32, 2>& contacts, bool hit)
{
	// The watch runs only while it can lead somewhere, in the fight, with the dummy left to Dummy Action.
	const bool watching = offense_reacts() && dummy.state == dummy_state::idle && in_match;
	if (!watching)
	{
		// The count is cleared when the watch starts again.
		contact.watching = false;
		contact.ready = false;
		return;
	}
	if (!contact.watching)
	{
		// The watch starts from this boundary's reading, so reactions, restarts, round starts and setting changes all
		// clear the count.
		contact.tracker = {};
		contact.tracker.previous_rest = dummy.rest;
		contact.reaction_count.reset();
		contact.watching = true;
		contact.ready = false;
		return;
	}
	if (!frame_advanced || contact.ready)
		return;
	using event = movement::contact_tracker::event;
	contact.reaction_count.applied(true, offense.counted, offense.times, contacts[0]);
	contact.reaction_count.applied(false, offense.counted, offense.times, contacts[1]);
	// The game's free-next reading lets the reaction start on the first actionable frame; under the wake-up control the
	// rest reading still decides.
	const bool free_next = boundary_counter_valid && !escapes.reactions.wakeup_control.engaged &&
	                       pbd::practice::dummy_move::can_act_next(move_bank.get(), boundary_counter);
	const auto seen = contact.tracker.observe(hit, dummy.rest, dummy.facing.verdict, contacts[0] || contacts[1], free_next);
	if (seen == event::contact)
		dummy.log(practice_row("dummy_contact", index)
				.boolean("hit", hit)
				.boolean("rest", dummy.rest)
				.fields(dummy.facing_fields())
				.line());
	else if (seen == event::ready || seen == event::dropped)
	{
		contact.ready = seen == event::ready && contact.reaction_count.ready();
		if (seen == event::dropped)
			contact.reaction_count.reset();
		dummy.log(practice_row(seen == event::ready ? "dummy_contact_recovered" : "dummy_contact_dropped", index)
				.integer("frames", contact.tracker.waited)
				.boolean("series_hit", contact.tracker.series_hit)
				.integer("counted", contact.reaction_count.seen)
				.boolean("due", contact.ready)
				.boolean("game_free", free_next)
				.boolean("rest", dummy.rest)
				.fields(dummy.facing_fields())
				.line());
	}
}

bool pbd::session_runtime::dummy_options::offense_reacts() const
{
	if (move_reactions_on())
		return false;
	if (!dummy.enabled || training_mode != pbd::practice::training_mode::offense || offense_off)
		return false;
	if (offense.reaction.kind == pbd::practice::after_contact::movement)
		return !movement.input_sequence.empty();
	return offense.reaction.kind == pbd::practice::after_contact::action &&
	       offense.reaction.slot < dummy.slots.size() &&
	       dummy.slots[offense.reaction.slot].playable();
}

bool pbd::session_runtime::dummy_options::offense_movement_on() const
{
	return dummy.enabled && training_mode == pbd::practice::training_mode::offense &&
	       !move_reactions_on() && !movement.input_sequence.empty() && !offense_off;
}

// During playback a hit pauses it and hands the dummy to the game's Dummy Action until it can act, so no input comes out of a
// combo.
void pbd::session_runtime::contact_watch::update_hit_pause(u32 index, bool hit)
{
	const bool was_paused = movement.pause.active;
	movement.pause.observe(hit, dummy.rest);
	if (!was_paused && movement.pause.active)
		dummy.log(practice_row("dummy_game_getup", index)
				.integer("cycle", dummy.cycles)
				.integer("phase", static_cast<u32>(dummy.phase))
				.boolean("rest", dummy.rest)
				.fields(dummy.facing_fields())
				.line());
	if (was_paused && !movement.pause.active)
		dummy.log(practice_row("dummy_movement_resume", index)
				.integer("cycle", dummy.cycles)
				.integer("frames", movement.pause.waited)
				.boolean("seen_away", movement.pause.left)
				.boolean("rest", dummy.rest)
				.fields(dummy.facing_fields())
				.line());
}

// A hit ends the action it lands in, since the rest of the take would come out of it as a fragment, and sends the movement
// back to its first pass.
void pbd::session_runtime::contact_watch::interrupt_playback(u32 index)
{
	if (dummy.phase == cycle_phase::action)
	{
		dummy.log(practice_row("dummy_action_hit", index)
				.integer("cycle", dummy.cycles)
				.integer("slot", dummy.play_slot + 1)
				.integer("position", dummy.play_pos)
				.line());
		dummy.phase = cycle_phase::recovery;
		dummy.waited = 0;
		dummy.moved = true;
		dummy.restart_action();
	}
	else if (dummy.phase == cycle_phase::gap)
	{
		if (dummy.movement_started)
			dummy.log(practice_row("dummy_movement_hit", index)
					.integer("cycle", dummy.cycles)
					.integer("position", dummy.movement_pos)
					.boolean("rest", dummy.rest)
					.fields(dummy.facing_fields())
					.line());
		if (!dummy.rest)
			dummy.gap_hit = true;
		dummy.restart_movement();
		dummy.turn.reset();
	}
}

bool pbd::session_runtime::dummy_playback::choose_reaction_slot()
{
	const u32 slot = offense.reaction.slot;
	if (slot >= dummy.slots.size() || !dummy.slots[slot].playable())
	{
		dummy.have_play_slot = false;
		return false;
	}
	dummy.play_slot = slot;
	dummy.play_pos = 0;
	dummy.have_play_slot = true;
	dummy.pick_slot_move(slot, move_bank);
	return true;
}

// Throw Escape takes priority while the dummy is held in an open escape window, for a few frames at most.
std::optional<u16> pbd::session_runtime::dummy_escapes::dummy_throw_escape(u32 index)
{
	using pbd::practice::throw_escape_option;
	auto& escape = reactions.throw_escape_control;
	const auto option = offense.throw_escape;
	if (option == throw_escape_option::none)
	{
		escape.reset();
		return std::nullopt;
	}
	const auto held = pbd::practice::native::read_throw_escape();
	if (escape.fresh(held))
	{
		escape.begin(*held, pbd::practice::throw_escape_breaks(option, option == throw_escape_option::random ? dummy.random() : 0));
		dummy.log(practice_row("throw_escape", index)
				.integer("move", held->allocation)
				.integer("wanted", held->wanted)
				.boolean("breaks", escape.breaks)
				.line());
	}
	const bool owned = escape.owns();
	const auto word = escape.next(held);
	if (owned && !escape.owns() && held)
		dummy.log(practice_row("throw_escape_given", index)
				.integer("given", held->given)
				.integer("presses", escape.presses)
				.line());
	return word;
}

std::optional<u16> pbd::session_runtime::dummy_escapes::dummy_wakeup_word(u32 index)
{
	auto& control = reactions.wakeup_control;
	const auto floor = pbd::practice::native::read_wakeup();
	if (!floor)
	{
		control.reset();
		return std::nullopt;
	}
	const bool was_active = control.active;
	const auto word = sample_get_up(control, *floor, [&]
		{
			arm_wakeup();
		});
	if (was_active != control.active)
		dummy.log(practice_row("practice_wakeup", index)
				.boolean("active", control.active)
				.integer("choice", static_cast<u32>(control.choice))
				.integer("floor_choice", static_cast<u32>(control.floor.plan.option))
				.integer("move", floor->allocation)
				.integer("position", static_cast<u32>(floor->position))
				.line());
	if (word)
		return movement::play_word(*word, sides.dummy());
	return control.armed && control.engaged ? std::optional<u16>(0) : std::nullopt;
}

// While the controller records P2, P1 has no live player to request a get-up. Supply the ordinary Stand Up input;
// the Wake-up menu still describes P2, whose recorded words must remain untouched.
u16 pbd::session_runtime::dummy_port::recording_wakeup()
{
	auto& control = reactions.recording_wakeup;
	const bool recording = dummy.state == dummy_state::recording || dummy.state == dummy_state::ready;
	if (!recording || !game.pause_valid || game.paused || dummy.mask_ui ||
		dummy.ignore_until_release || ignore_pad_until_release || overlay.claim)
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
	const auto word = sample_get_up(control, *floor, [&]
		{
			control.arm(pbd::practice::wakeup_option::stand_up);
		});
	return movement::play_word(word.value_or(0), sides.of(0).value_or(movement::screen_side::left));
}
