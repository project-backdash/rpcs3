#pragma once

namespace movement = pbd::practice::movement;
namespace pbd::session_runtime
{
	struct dummy_cycle_steps : dummy_word_steps
	{
		const std::optional<bool> rest;
		const movement::facing facing;
		std::optional<bool> start_rest;
		const movement::input_sequence& loop;
		bool paused = false, pass_start = false, first_pass = false, unrested = false, turning = false, hold = false;
		movement::screen_side gap_side{};
		movement::flow_plan plan{};
		movement::gap_frame frame{};
		dummy_cycle_steps(practice_steps steps, u32& tick) : dummy_word_steps{steps, tick}, rest(practice.dummy.rest), facing(practice.dummy.facing.verdict), loop(practice.movement.input_sequence) {}
		u16 run()
		{
			// Playback cycles through action, recovery gate, gap and ready gate. Only the gap plays the movement loop, and only
			// the action plays a recorded take; a phase that ends hands over within the same frame, so no frame is skipped.
			prepare_cycle();

			for (u32 handover = 0; handover < 4; ++handover)
			{
				if (practice.dummy.phase == dummy_recover)
				{
					if (const auto word = recover())
						return *word;
					continue;
				}
				if (practice.dummy.phase == dummy_gap)
				{
					if (const auto word = gap())
						return *word;
					continue;
				}
				if (practice.dummy.phase == dummy_ready)
				{
					if (const auto word = ready())
						return *word;
					continue;
				}
				if (const auto word = action())
					return *word;
			}
			return give(0);
		}

		void prepare_cycle()
		{
			// A reaction starts on the frame the game lets the dummy act, so until its first input that frame counts as
			// rest.
			const bool reaction_free = practice.dummy.once && practice.boundary_counter_valid &&
			                           pbd::practice::dummy_move::can_act_next(practice.move_bank.get(), practice.boundary_counter);
			start_rest = reaction_free ? std::optional<bool>(true) : rest;
		}

		u16 give(u16 word)
		{
			practice.dummy.neutral_run = word ? 0u : (std::min)(practice.dummy.neutral_run + 1, 0xffffu);
			return word;
		}

		void log_wait(const char* gate, movement::settle result, u32 frames)
		{
			const auto& sample = practice.movement.moves[1];
			practice_dummy_log(fmt::format("{\"type\":\"dummy_wait\",\"boundary\":%u,\"cycle\":%u,\"gate\":\"%s\",\"frames\":%u,\"result\":\"%s\",\"reader\":\"%s\",\"move\":%s,\"rest\":%s,\"neutral_run\":%u,\"moved\":%s%s}\n",
				index, practice.dummy.cycles, gate, frames, movement::settle_text(result),
				rest ? "move_entry" : "none", sample ? std::to_string(sample->entry) : std::string("null"), rest ? json_bool(*rest) : "null",
				practice.dummy.neutral_run, json_bool(practice.dummy.moved), practice_facing_json()));
		}

		// Facing-only caps count toward distrusting an unproven reading; facing P1 proves it and clears that count.
		void facing_gate_end(bool held_to_cap)
		{
			if (held_to_cap)
			{
				if (!practice.dummy.facing.proven && ++practice.dummy.facing.caps == rollback_engine::settle_distrust_caps)
					practice_dummy_log(fmt::format("{\"type\":\"dummy_facing_set_aside\",\"boundary\":%u,\"caps\":%u}\n",
						index, practice.dummy.facing.caps));
			}
			else if (facing == movement::facing::toward)
			{
				practice.dummy.facing.caps = 0;
				practice.dummy.facing.proven = true;
			}
		}

		// Turn toward P1 on the dummy's input side, with neutral input between taps.
		u16 practice_dummy_turn_word(const char* gate, u32 waited)
		{
			if (practice.dummy.turn.tap_starts())
				practice_dummy_log(fmt::format("{\"type\":\"dummy_turn\",\"boundary\":%u,\"cycle\":%u,\"gate\":\"%s\",\"tap\":%u,\"waited\":%u,\"side\":\"%s\"%s}\n",
					index, practice.dummy.cycles, gate, practice.dummy.turn.taps() + 1, waited,
					movement::side_text(practice_dummy_side()), practice_facing_json()));
			return movement::play_word(practice.dummy.turn.next(), practice_dummy_side());
		}

		std::optional<u16> recover()
		{
			// After the action's last input: neutral until the dummy is back at rest; during a hit pause the gate only
			// counts.
			if (rest == false)
				practice.dummy.moved = true;
			if (practice.movement.pause.active)
			{
				practice.dummy.gate++;
				return give(0);
			}
			const auto verdict = movement::recovery_verdict(rest, practice.dummy.gate, practice.dummy.moved);
			if (verdict == movement::settle::waiting)
			{
				practice.dummy.gate++;
				return give(0);
			}
			log_wait("recovery", verdict, practice.dummy.gate);
			// A gate the reading contradicted extends the run that sets it aside for this character; a capped hit pause
			// says nothing.
			const bool pause_capped = verdict == movement::settle::capped && practice.movement.pause.capped;
			if (!pause_capped && ((verdict == movement::settle::capped && rest == false) || verdict == movement::settle::unconfirmed))
			{
				if (++practice.dummy.caps == rollback_engine::settle_distrust_caps)
					practice_dummy_log(fmt::format("{\"type\":\"dummy_reader_set_aside\",\"boundary\":%u,\"caps\":%u,\"last\":\"%s\"}\n",
						index, practice.dummy.caps, movement::settle_text(verdict)));
			}
			else if (!pause_capped && practice.dummy.caps < rollback_engine::settle_distrust_caps)
				practice.dummy.caps = 0;
			if (practice.dummy.once)
			{
				// Both a recorded response and a sidestep finish when the dummy recovers.
				end_reaction("after_contact_done");
				return give(0);
			}
			if (!next_cycle())
				return give(0);
			return std::nullopt;
		}

		std::optional<u16> gap()
		{
			// The Action Interval: the movement loop plays only here, and with no action it never runs out.
			if (!practice.dummy.have_play_slot)
			{
				if (practice_dummy_available() && practice_dummy_choose_slot())
					practice.dummy.wait = 0;
				else if (!practice.dummy.once)
					practice.dummy.wait = (std::max)(practice.dummy.wait, 1u);
			}
			// A one-shot movement plays only before an action (or once after a contact): with none, playback ends and the
			// dummy follows the game's Dummy Action.
			if (!practice.dummy.have_play_slot && !practice_movement_alone())
			{
				practice.dummy.state = dummy_state::idle;
				practice.movement.pos = 0;
				practice.dummy.wait = 0;
				practice_dummy_log(fmt::format("{\"type\":\"dummy_play_stop\",\"boundary\":%u,\"reason\":\"nothing_to_play\"}\n", index));
				return give(0);
			}
			prepare_gap_frame();
			if (!frame.done)
			{
				if (hold)
				{
					if (!paused)
						practice.dummy.move_gate++;
					if (turning)
						return give(practice_dummy_turn_word("movement", practice.dummy.move_gate));
				}
				else if (pass_start)
				{
					const bool capped = practice.dummy.move_gate >= movement::settle_cap_frames;
					if (first_pass || practice.dummy.move_gate)
						log_wait("movement", capped ? movement::settle::capped : movement::settle::actionable, practice.dummy.move_gate);
					// Only a cap the facing alone caused counts against the facing reading: the rest reading may have held
					// the dummy too.
					facing_gate_end(capped && movement::faces_away(facing) && !unrested);
					practice.dummy.move_gate = 0;
					practice.movement.started = true;
					practice.dummy.turn.reset();
				}
				// Releasing the tap starts the sidestep. Keep the controller neutral through
				// recovery so restoring Standing Guard cannot cancel the step.
				if (practice.dummy.once && loop.tap && practice.movement.pos == loop.frames.size())
					practice.dummy.phase = dummy_recover;
				return give(frame.word);
			}
			if (frame.flow)
			{
				begin_flow();
				return std::nullopt;
			}
			if (practice.dummy.gap_over)
				practice_dummy_log(fmt::format("{\"type\":\"dummy_movement\",\"boundary\":%u,\"cycle\":%u,\"finished_pass_frames\":%u}\n",
					index, practice.dummy.cycles, practice.dummy.gap_over));
			if (practice.dummy.once)
			{
				// The movement after a contact has had its time: the dummy goes back to the game's Dummy Action
				// (practice_dummy_route restores it for this frame) and the contact watch resumes.
				practice.dummy.state = dummy_state::idle;
				practice.dummy.once = false;
				practice.dummy.have_play_slot = false;
				practice.movement.pos = 0;
				practice.dummy.wait = 0;
				practice_dummy_log(fmt::format("{\"type\":\"dummy_play_stop\",\"boundary\":%u,\"reason\":\"after_contact_done\"}\n", index));
				return give(0);
			}
			practice.dummy.gate = 0;
			practice.dummy.phase = dummy_ready;
			return std::nullopt;
		}

		std::optional<u16> ready()
		{
			// Before the action: neutral until the dummy is at rest, has a clean lead-in and faces P1; one facing away
			// is turned with forward taps first.
			if (practice.movement.pause.active)
				return give(0);
			if (practice.dummy.turn.active(facing, practice.dummy.gate < movement::settle_cap_frames && rest != false))
			{
				practice.dummy.gate++;
				return give(practice_dummy_turn_word("ready", practice.dummy.gate));
			}
			const auto verdict = movement::with_facing(movement::ready_verdict(start_rest, practice.dummy.gate, practice.dummy.neutral_run),
				facing, practice.dummy.gate);
			if (verdict == movement::settle::waiting)
			{
				practice.dummy.gate++;
				return give(0);
			}
			log_wait("ready", verdict, practice.dummy.gate);
			facing_gate_end((verdict == movement::settle::capped || verdict == movement::settle::skipped) && movement::faces_away(facing) &&
							movement::ready_verdict(rest, 0, practice.dummy.neutral_run) != movement::settle::waiting);
			if (verdict == movement::settle::skipped)
			{
				// Still backturned at the cap: the take would come out as the back-turned move, so this cycle has no
				// action. Not through the recovery gate, which would count the missing move against the rest reading.
				practice.dummy.gate = 0;
				practice.dummy.moved = false;
				practice.dummy.turn.reset();
				if (practice_dummy_reacting())
				{
					end_reaction("backturned");
					return give(0);
				}
				if (!next_cycle())
					return give(0);
				return std::nullopt;
			}
			practice.dummy.gate = 0;
			practice.dummy.play_pos = 0;
			practice.dummy.moved = false;
			practice.dummy.turn.reset();
			practice.dummy.flow = {};
			practice.dummy.flow_given = 0;
			practice.dummy.play_first = 0;
			practice.dummy.phase = dummy_action;
			return std::nullopt;
		}

		std::optional<u16> action()
		{
			// The lead-in of a movement that handed over to this action, before the take's first input: a wavedash's
			// Wavedash End, a release.
			if (practice.dummy.flow_given < practice.dummy.flow.frames())
				return give(movement::play_word(practice.dummy.flow.word(practice.dummy.flow_given++), practice_dummy_side()));
			if (!practice.dummy.have_play_slot || practice.dummy.play_slot >= practice.dummy.slots.size())
			{
				if (!practice_dummy_choose_slot())
				{
					// No action left: a continuous movement carries on alone, or with Neutral or a one-shot playback ends. A
					// reaction whose slot cannot play ends too (the Movement is not part of it).
					practice.dummy.have_play_slot = false;
					if (practice_dummy_reacting())
					{
						practice.dummy.once = false;
						practice.dummy.reaction = false;
						practice.dummy.state = dummy_state::idle;
						return give(0);
					}
					if (!practice_movement_alone())
					{
						practice.dummy.state = dummy_state::idle;
						return give(0);
					}
					practice.movement.pos = 0;
					practice.dummy.gap_over = 0;
					practice.dummy.gap_hit = false;
					practice.dummy.gate = 0;
					practice.dummy.move_gate = 0;
					practice.movement.started = false;
					practice.dummy.wait = 1;
					practice.dummy.phase = dummy_gap;
					return std::nullopt;
				}
			}
			auto& slot = practice.dummy.slots[practice.dummy.play_slot];
			const auto input_sequence = practice_slot_frames(slot);
			if (practice.dummy.play_pos >= input_sequence.size())
			{
				// The take's last input has been given (Trim Neutral leaves no trailing wait in the take).
				practice.dummy.gate = 0;
				practice.dummy.phase = dummy_recover;
				return std::nullopt;
			}
			if (practice.dummy.play_pos > practice.dummy.play_first && rest == false)
				practice.dummy.moved = true;
			const u16 recorded_word = input_sequence[practice.dummy.play_pos++];
			// The relative take becomes pad directions with the side the game reads this frame with, so forward stays
			// toward the opponent after a side swap.
			const auto side = practice_dummy_side();
			const u16 word = movement::play_word(recorded_word, side);
			if (practice.dummy.play_pos == practice.dummy.play_first + 1)
				practice_dummy_log(fmt::format("{\"type\":\"dummy_play_sample\",\"boundary\":%u,\"slot\":%u,\"word\":%u,\"frame\":0,\"pass\":%u,\"recorded_side\":\"%s\",\"side\":\"%s\",\"side_read\":%s%s}\n",
					index, practice.dummy.play_slot + 1, word, playback.takeover.restore_pass, movement::side_text(slot.side),
					movement::side_text(side), json_bool(practice.side_of(1).has_value()), practice_facing_json()));
			return give(word);
		}

		void prepare_gap_frame()
		{
			// A movement pass starts only with the dummy facing P1, the first at rest too, held at the pass start for
			// at most the gates' cap; during a hit pause the game drives the dummy.
			paused = practice.movement.pause.active;
			pass_start = movement::pass_due(loop, practice.movement.pos, practice.dummy.wait);
			first_pass = !practice.movement.started;
			unrested = (first_pass || loop.rest_each_pass) && (first_pass ? start_rest : rest) == false;
			turning = pass_start && !paused && !unrested &&
			          practice.dummy.turn.active(facing, practice.dummy.move_gate < movement::settle_cap_frames && rest != false);
			hold = pass_start && (paused || turning || ((unrested || movement::faces_away(facing)) && practice.dummy.move_gate < movement::settle_cap_frames));
			// Only Defense's gaps hand straight over to an action in the same frame; Offense's reaction starts through
			// the ready gate.
			const bool action_follows = loop.flow_at && practice.dummy.have_play_slot && !practice.dummy.once &&
			                            practice.dummy.play_slot < practice.dummy.slots.size() &&
			                            practice_slot_playable(practice.dummy.slots[practice.dummy.play_slot]);
			gap_side = practice_dummy_side();
			plan = action_follows ? movement::plan_flow(loop, practice_slot_frames(practice.dummy.slots[practice.dummy.play_slot]),
										gap_side, practice.movement.wavedash_end, practice.movement.dash_end) :
			                        movement::flow_plan{};
			frame = movement::gap_word(loop, practice.movement.pos, practice.dummy.wait, practice.dummy.gap_over,
				gap_side, hold, movement::may_flow(loop, action_follows, facing, practice.dummy.gap_hit) ? plan.at : 0u);
		}

		void begin_flow()
		{
			if (frame.flow)
			{
				practice_dummy_log(fmt::format("{\"type\":\"dummy_flow\",\"boundary\":%u,\"cycle\":%u,\"slot\":%u,\"movement\":%u,\"at\":%u,\"end_neutral_frames\":%u,\"end_frames\":%u,\"end\":\"%s\",\"release_frames\":%u,\"skipped_neutral\":%u,\"finished_pass_frames\":%u,\"side\":\"%s\"%s}\n",
					index, practice.dummy.cycles, practice.dummy.play_slot + 1, static_cast<u32>(practice_active_movement()), plan.at,
					plan.neutral_frames, plan.lead_frames, plan.lead_frames ? movement::direction_text(plan.lead_word, movement::screen_side::left) : std::string(),
					plan.release_frames, plan.first, practice.dummy.gap_over, movement::side_text(gap_side), practice_facing_json()));
				facing_gate_end(false);
				practice.dummy.gate = 0;
				practice.dummy.moved = false;
				practice.dummy.turn.reset();
				practice.dummy.play_pos = plan.first;
				practice.dummy.play_first = plan.first;
				practice.dummy.flow = plan;
				practice.dummy.flow_given = 0;
				practice.dummy.phase = dummy_action;
				return;
			}
		}
	};
} // namespace pbd::session_runtime
