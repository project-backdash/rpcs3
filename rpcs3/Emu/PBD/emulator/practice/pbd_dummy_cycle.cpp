// Plays the Practice dummy's cycle.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_movement_observation.h"
#include "Emu/PBD/core/practice/pbd_movement_presets.h"
#include "Emu/PBD/core/practice/pbd_movement_recovery.h"
#include "Emu/PBD/core/practice/pbd_movement_sequence.h"
#include "Emu/PBD/core/practice/pbd_movement_transitions.h"

#include <algorithm>
#include <optional>
#include <string>

namespace movement = pbd::practice::movement;

namespace pbd::session_runtime
{
	struct dummy_cycle_steps : dummy_word_steps
	{
		const practice_sides& sides;
		// The game's frame counter at this boundary, when the last boundary left it readable.
		const u32& boundary_counter;
		const bool& boundary_counter_valid;
		const u32& restores; // how often a moment was gone back to
		const std::optional<bool> rest;
		const movement::facing facing;
		std::optional<bool> start_rest;
		const movement::input_sequence& loop;
		bool paused = false, pass_start = false, first_pass = false, unrested = false, turning = false, hold = false;
		movement::screen_side gap_side{};
		movement::flow_plan plan{};
		movement::gap_frame frame{};
		dummy_cycle_steps(dummy_word_steps steps, const practice_sides& both_sides, const u32& counter, const bool& counter_valid,
			const u32& restore_count)
			: dummy_word_steps{steps}, sides(both_sides), boundary_counter(counter), boundary_counter_valid(counter_valid),
			  restores(restore_count), rest(dummy.rest), facing(dummy.facing.verdict), loop(movement.input_sequence) {}
		u16 next_word()
		{
			prepare_cycle();
			// A phase that ends hands over within the same frame, so no frame is skipped.
			for (u32 handover = 0; handover < 4; ++handover)
				if (const auto word = play_phase())
					return *word;
			return give(0);
		}

		// The frame's word, or none when the phase ended without one.
		std::optional<u16> play_phase()
		{
			switch (dummy.phase)
			{
			case cycle_phase::recovery: return recover();
			case cycle_phase::gap: return gap();
			case cycle_phase::ready: return ready();
			case cycle_phase::action: return action();
			}
			return give(0);
		}

		void prepare_cycle()
		{
			// A reaction starts on the frame the game lets the dummy act, so until its first input that frame counts as
			// rest.
			const bool reaction_free = dummy.once && boundary_counter_valid &&
			                           pbd::practice::dummy_move::can_act_next(move_bank.get(), boundary_counter);
			start_rest = reaction_free ? std::optional<bool>(true) : rest;
		}

		u16 give(u16 word)
		{
			dummy.neutral_run = word ? 0u : (std::min)(dummy.neutral_run + 1, 0xffffu);
			return word;
		}

		void log_wait(const char* reason, movement::settle result, u32 frames)
		{
			const auto& sample = movement.moves[1];
			dummy.log(practice_row("dummy_wait", index)
					.integer("cycle", dummy.cycles)
					.string("gate", reason)
					.integer("frames", frames)
					.string("result", movement::settle_text(result))
					.string("reader", rest ? "move_entry" : "none")
					.integer("move", sample ? std::optional<u32>(sample->entry) : std::nullopt)
					.boolean("rest", rest)
					.integer("neutral_run", dummy.neutral_run)
					.boolean("moved", dummy.moved)
					.fields(dummy.facing_fields())
					.line());
		}

		// Waits that only the facing held to their cap add up until the reading is set aside; facing P1 proves it and clears
		// the count.
		void count_facing_cap(bool held_to_cap)
		{
			if (held_to_cap)
			{
				if (!dummy.facing_proven && ++dummy.facing_caps == settle_distrust_caps)
					dummy.log(practice_row("dummy_facing_set_aside", index)
							.integer("caps", dummy.facing_caps)
							.line());
			}
			else if (facing == movement::facing::toward)
			{
				dummy.facing_caps = 0;
				dummy.facing_proven = true;
			}
		}

		// Turn toward P1 on the dummy's input side, with neutral input between taps.
		u16 turn_word(const char* reason, u32 waited)
		{
			if (dummy.turn.tap_starts())
				dummy.log(practice_row("dummy_turn", index)
						.integer("cycle", dummy.cycles)
						.string("gate", reason)
						.integer("tap", dummy.turn.taps() + 1)
						.integer("waited", waited)
						.string("side", movement::side_text(sides.dummy()))
						.fields(dummy.facing_fields())
						.line());
			return movement::play_word(dummy.turn.next(), sides.dummy());
		}

		std::optional<u16> recover()
		{
			// After the action's last input: neutral until the dummy is back at rest.
			if (rest == false)
				dummy.moved = true;
			if (movement.pause.active)
			{
				dummy.waited++;
				return give(0);
			}
			const auto verdict = movement::recovery_verdict(rest, dummy.waited, dummy.moved);
			if (verdict == movement::settle::waiting)
			{
				dummy.waited++;
				return give(0);
			}
			log_wait("recovery", verdict, dummy.waited);
			judge_rest_reading(verdict);
			if (dummy.once)
			{
				// Both a recorded response and a sidestep finish when the dummy recovers.
				dummy.cycles++;
				end_routine("after_contact_done");
				return give(0);
			}
			if (!next_cycle())
				return give(0);
			return std::nullopt;
		}

		// Recoveries that contradict the rest reading add up until it is set aside for this character; one that ends well
		// clears the count. A hit pause that ran to its cap says nothing.
		void judge_rest_reading(movement::settle verdict)
		{
			const bool capped = verdict == movement::settle::capped;
			if (capped && movement.pause.capped)
				return;
			if ((capped && rest == false) || verdict == movement::settle::unconfirmed)
			{
				if (++dummy.caps == settle_distrust_caps)
					dummy.log(practice_row("dummy_reader_set_aside", index)
							.integer("caps", dummy.caps)
							.string("last", movement::settle_text(verdict))
							.line());
			}
			else if (dummy.caps < settle_distrust_caps)
				dummy.caps = 0;
		}

		std::optional<u16> gap()
		{
			// The Action Interval: the movement loop plays only here, and with no action it never runs out.
			if (!dummy.have_play_slot)
			{
				if (dummy_available() && dummy_choose_slot())
					dummy.wait = 0;
				else if (!dummy.once)
					dummy.wait = (std::max)(dummy.wait, 1u);
			}
			// A one-shot movement plays only before an action (or once after a contact): with none, playback ends and the
			// dummy follows the game's Dummy Action.
			if (!dummy.have_play_slot && !movement_alone())
			{
				end_routine("nothing_to_play");
				return give(0);
			}
			prepare_gap_frame();
			if (!frame.done)
			{
				if (hold)
				{
					if (!paused)
						dummy.pass_waited++;
					if (turning)
						return give(turn_word("movement", dummy.pass_waited));
				}
				else if (pass_start)
				{
					const bool capped = dummy.pass_waited >= movement::settle_cap_frames;
					if (first_pass || dummy.pass_waited)
						log_wait("movement", capped ? movement::settle::capped : movement::settle::actionable, dummy.pass_waited);
					// Only a cap the facing alone caused counts against the facing reading: the rest reading may have held
					// the dummy too.
					count_facing_cap(capped && movement::faces_away(facing) && !unrested);
					dummy.pass_waited = 0;
					dummy.movement_started = true;
					dummy.turn.reset();
				}
				// Releasing the tap starts the sidestep. Keep the controller neutral through
				// recovery so restoring Standing Guard cannot cancel the step.
				if (dummy.once && loop.tap && dummy.movement_pos == loop.frames.size())
					dummy.phase = cycle_phase::recovery;
				return give(frame.word);
			}
			if (frame.flow)
			{
				begin_flow();
				return std::nullopt;
			}
			if (dummy.gap_over)
				dummy.log(practice_row("dummy_movement", index)
						.integer("cycle", dummy.cycles)
						.integer("finished_pass_frames", dummy.gap_over)
						.line());
			if (dummy.once)
			{
				// The movement after a contact has had its time.
				end_routine("after_contact_done");
				return give(0);
			}
			dummy.waited = 0;
			dummy.phase = cycle_phase::ready;
			return std::nullopt;
		}

		std::optional<u16> ready()
		{
			// Before the action: neutral until the dummy is at rest, has a clean lead-in and faces P1; one facing away
			// is turned with forward taps first.
			if (movement.pause.active)
				return give(0);
			const bool may_turn = dummy.waited < movement::settle_cap_frames && rest != false;
			if (dummy.turn.active(facing, may_turn))
			{
				dummy.waited++;
				return give(turn_word("ready", dummy.waited));
			}
			const auto settled = movement::ready_verdict(start_rest, dummy.waited, dummy.neutral_run);
			const auto verdict = movement::with_facing(settled, facing, dummy.waited);
			if (verdict == movement::settle::waiting)
			{
				dummy.waited++;
				return give(0);
			}
			log_wait("ready", verdict, dummy.waited);
			const bool held_to_cap = verdict == movement::settle::capped || verdict == movement::settle::skipped;
			const bool facing_alone = movement::faces_away(facing) &&
			                          movement::ready_verdict(rest, 0, dummy.neutral_run) != movement::settle::waiting;
			count_facing_cap(held_to_cap && facing_alone);
			if (verdict == movement::settle::skipped)
			{
				// Still backturned at the cap: the take would come out as the back-turned move, so this cycle has no
				// action. Not through the recovery, which would count the missing move against the rest reading.
				dummy.waited = 0;
				dummy.moved = false;
				dummy.turn.reset();
				if (dummy.reacting())
				{
					dummy.cycles++;
					end_routine("backturned");
					return give(0);
				}
				if (!next_cycle())
					return give(0);
				return std::nullopt;
			}
			dummy.restart_action();
			dummy.waited = 0;
			dummy.moved = false;
			dummy.turn.reset();
			dummy.phase = cycle_phase::action;
			return std::nullopt;
		}

		std::optional<u16> action()
		{
			// The lead-in of a movement that handed over to this action, before the take's first input: a wavedash's
			// Wavedash End, a release.
			if (dummy.flow_given < dummy.flow.frames())
				return give(movement::play_word(dummy.flow.word(dummy.flow_given++), sides.dummy()));
			if (!dummy.have_play_slot || dummy.play_slot >= dummy.slots.size())
			{
				if (!dummy_choose_slot())
				{
					// No action left: a continuous movement carries on alone, or with Neutral or a one-shot playback ends. A
					// reaction whose slot cannot play ends too (the Movement is not part of it).
					if (dummy.reacting() || !movement_alone())
					{
						end_routine("nothing_to_play");
						return give(0);
					}
					dummy.restart_gap();
					dummy.wait = 1;
					dummy.phase = cycle_phase::gap;
					return std::nullopt;
				}
			}
			auto& slot = dummy.slots[dummy.play_slot];
			const auto input_sequence = slot.play_words();
			if (dummy.play_pos >= input_sequence.size())
			{
				// The take's last input has been given (Trim Neutral leaves no trailing wait in the take).
				dummy.waited = 0;
				dummy.phase = cycle_phase::recovery;
				return std::nullopt;
			}
			if (dummy.play_pos > dummy.play_first && rest == false)
				dummy.moved = true;
			const u16 recorded_word = input_sequence[dummy.play_pos++];
			// The relative take becomes pad directions with the side the game reads this frame with, so forward stays
			// toward the opponent after a side swap.
			const auto side = sides.dummy();
			const u16 word = movement::play_word(recorded_word, side);
			if (dummy.play_pos == dummy.play_first + 1)
				dummy.log(practice_row("dummy_play_sample", index)
						.integer("slot", dummy.play_slot + 1)
						.integer("word", word)
						.integer("frame", 0)
						.integer("pass", restores)
						.string("recorded_side", movement::side_text(slot.side))
						.string("side", movement::side_text(side))
						.boolean("side_read", sides.of(1).has_value())
						.fields(dummy.facing_fields())
						.line());
			return give(word);
		}

		void prepare_gap_frame()
		{
			// A movement pass starts only with the dummy facing P1, the first at rest too, held at the pass start for
			// at most settle_cap_frames; during a hit pause the game drives the dummy.
			paused = movement.pause.active;
			pass_start = movement::pass_due(loop, dummy.movement_pos, dummy.wait);
			first_pass = !dummy.movement_started;
			unrested = (first_pass || loop.rest_each_pass) && (first_pass ? start_rest : rest) == false;
			const bool below_cap = dummy.pass_waited < movement::settle_cap_frames;
			turning = pass_start && !paused && !unrested && dummy.turn.active(facing, below_cap && rest != false);
			const bool dummy_unready = unrested || movement::faces_away(facing);
			hold = pass_start && (paused || turning || (dummy_unready && below_cap));
			// Only Defense's gaps hand straight over to an action in the same frame; Offense's reaction waits until the dummy
			// is ready.
			const bool action_follows = loop.flow_at && dummy.have_play_slot && !dummy.once &&
			                            dummy.play_slot < dummy.slots.size() &&
			                            dummy.slots[dummy.play_slot].playable();
			gap_side = sides.dummy();
			plan = {};
			if (action_follows)
			{
				const auto& slot = dummy.slots[dummy.play_slot];
				plan = movement::plan_flow(loop, slot.play_words(), gap_side,
					defense.wavedash_end, defense.dash_end, slot.moves.empty() && !slot.trim_neutral);
			}
			const u32 flow_at = movement::may_flow(loop, action_follows, facing, dummy.gap_hit) ? plan.at : 0u;
			frame = movement::gap_word(loop, dummy.movement_pos, dummy.wait, dummy.gap_over, gap_side, hold, flow_at);
		}

		// The movement hands over to the action in this frame, without waiting until the dummy is ready.
		void begin_flow()
		{
			dummy.log(practice_row("dummy_flow", index)
					.integer("cycle", dummy.cycles)
					.integer("slot", dummy.play_slot + 1)
					.integer("movement", static_cast<u32>(active_movement()))
					.integer("at", plan.at)
					.integer("end_neutral_frames", plan.neutral_frames)
					.integer("end_frames", plan.lead_frames)
					.string("end", plan.lead_frames ? movement::direction_text(plan.lead_word, movement::screen_side::left) : std::string())
					.integer("release_frames", plan.release_frames)
					.integer("skipped_neutral", plan.first)
					.integer("finished_pass_frames", dummy.gap_over)
					.string("side", movement::side_text(gap_side))
					.fields(dummy.facing_fields())
					.line());
			count_facing_cap(false);
			dummy.restart_action(plan);
			dummy.waited = 0;
			dummy.moved = false;
			dummy.turn.reset();
			dummy.phase = cycle_phase::action;
		}
	};
} // namespace pbd::session_runtime

u16 pbd::session_runtime::practice_steps::dummy_word(u32 index)
{
	if (const auto result = port().dummy_word_without_cycle(index))
		return *result;
	return dummy_cycle_steps{{playback(), index}, practice.sides, practice.boundary_counter,
		practice.boundary_counter_valid, run.restores}
	    .next_word();
}
