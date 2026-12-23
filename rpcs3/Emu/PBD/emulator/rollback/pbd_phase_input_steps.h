#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::session_runtime
{
	struct phase_input_steps : tick_dispatch
	{
		const bool lockstep;
		bool predicted = false, bootstrap = false;
		u32 delay_here = 0, limit = 0, target = 0, for_tick = 0, start = 0;
		u16 physical = 0, sample = 0, newest = 0, edge_deferred = 0, edge_carried = 0;
		const char* how = "assigned";
		phase_input_steps(tick_dispatch& call, bool locked) : tick_dispatch(call), lockstep(locked) {}
		void run()
		{
			if (match.peer.live.enabled && pbd::fight_tape_enabled())
			{
				assign_fight_tape();
				return;
			}
			// Phase delay: fix the tick this boundary's entry sample feeds before the boundary's datagram goes out;
			// each sample is placed once.
			if (match.peer.live.enabled && match.peer.phase_delay && engine.history.entry_sampled[index] && !engine.history.entry_assigned[index])
			{
				engine.history.entry_assigned[index] = 1;
				physical = engine.history.entry_sample[index];
				match.peer.live.suppress &= physical; // a masked button is free again once it has been released
				sample = physical & ~match.peer.live.suppress;
				if (sample != physical)
					match.peer.live.suppressed_values++;
				newest = match.peer.live.assigned_any ? engine.history.live_inputs[match.peer.live.assigned_through] : u16{0};
				// A change takes effect before this boundary's delay is read: per seat at once, otherwise at the round call.
				if (match.delay_changes() && !match.peer.delay_locked)
				{
					if (match.peer.seat_delay)
						apply_delay_step();
					else
						apply_round_delay();
				}
				if (match.peer.input_delay == 0)
				{
					// Every sample up to this one has its tick or was dropped here, so none is left for entry_value() to merge.
					match.peer.live.entry_consumed_through = index;
					match.peer.live.entry_consumed_any = true;
				}
				delay_here = match.peer.input_delay;
				adapt_lockstep_delay();
				match.peer.lock_phase = lockstep;
				observe_round_call();
				// The shrink to D is finished BEFORE the predicted first actionable tick X: the start state's, or the one the
				// round call names.
				start = match.peer.predict_fight_start ? match.peer.fight_start : match.peer.round_start;
				predicted = start && index < start + 8 && engine.last_fight_index < start &&
				            delay_here > match.peer.input_delay && index + delay_here >= start;
				if (predicted)
					delay_here = match.peer.input_delay;
				limit = static_cast<u32>(engine.extent());
				target = index + delay_here;
				if (engine.live_stats)
					engine.live_pub.delay_now(delay_here);
				bootstrap = match.peer.live.bootstrap_sample && !match.peer.live.assigned_any;

				for_tick = target;
				fill_unassigned_inputs();
				assign_sample();
				if (for_tick != ~u32{0} && (!match.peer.live.assigned_any || for_tick > match.peer.live.assigned_through))
				{
					match.peer.live.assigned_through = for_tick;
					match.peer.live.assigned_any = true;
				}
				if (match.peer.input_trace)
					match.peer.input_trace->push({pbd::peer_input_trace::kind::assign, index, for_tick, sample, physical,
						match.peer.live.suppress, edge_deferred, edge_carried, delay_here, lockstep, predicted, how});
			}
		}

		// The round call: the pending phase during the round-call count names the update about to run, and the update
		// at round_call_updates is the first fight update.
		static constexpr u32 pending_phase_address = game_address::pending_phase, round_call_counter_address = game_address::round_call_counter;
		static constexpr u32 battle_scene = 17, round_call_phase = 4, fight_phase = 5, round_call_updates = 169;

		// The tick whose update is the round's first fight update, from the words read at boundary `at`; 0 while no round
		// call is in sight. `known` stands once the fight phase is pending.
		static constexpr u32 round_first_tick(u32 at, u32 scene, u32 pending, u32 counter, u32 known) noexcept
		{
			if (scene != battle_scene)
				return 0;
			if (pending == round_call_phase && counter <= round_call_updates)
				return at + (round_call_updates - counter);
			return pending == fight_phase ? known : 0;
		}

		// With no input delay the round call names the round's first fight tick ahead, read on lockstep boundaries
		// only; a wrong tick costs only this PC's own waits.
		void apply_round_delay()
		{
			// The lockstep round call precedes actionable inputs. Let the ordinary phase transition
			// fill or shrink the local queue, keeping every previously published tick fixed.
			u32 scene = 0, phase = 0;
			if (!lockstep || !pbd::session_runtime::read_word(pbd::supported_game::scene_address, scene) ||
				!pbd::session_runtime::read_word(pending_phase_address, phase))
				return;
			if (!match.peer.delay_choice.round(scene == battle_scene && phase == round_call_phase, match.peer.input_delay))
				return;
			if (engine.live_stats)
			{
				engine.live_pub.input_delay(match.peer.input_delay);
				engine.live_pub.next_delay(0);
			}
			publish_delay_board(match);
			const auto text = fmt::format("{\"type\":\"round_delay_applied\",\"boundary\":%u,\"role\":%u,\"input_delay\":%u}\n",
				index, match.peer.role, match.peer.input_delay);
			match.peer.file.write(text.data(), text.size());
		}

		// Per-seat delay: a change lands one frame per boundary, where it moves no fixed word and stretches no press. A raise
		// fills one tick with the newest fixed word, so it waits for a sample equal to that word with no carried or released
		// edge pending; a lower waits until the queue sits at the current lead, so its sample either repeats a fixed frame and
		// is dropped or keeps the old lead until the next repeat. A lockstep boundary queues its own larger lead, so there
		// only D moves.
		void apply_delay_step()
		{
			auto& choice = match.peer.delay_choice;
			if (!choice.pending)
				return;
			const u32 from = match.peer.input_delay, want = std::max(choice.pending - 1, choice.floor);
			if (want == from)
			{
				choice.pending = 0;
				publish_delay_board(match);
				return;
			}
			const bool raise = want > from;
			if (!lockstep)
			{
				const bool settled = match.peer.live.assigned_any && match.peer.live.assigned_through + 1 == index + from;
				if (raise ? sample != newest || match.peer.live.edge_carry || match.peer.live.released : !settled)
					return;
			}
			const u32 to = raise ? from + 1 : from - 1;
			match.peer.input_delay = to;
			match.peer.delay_steps++;
			engine.match_summary.delay_step(from, to);
			if (to == want)
				choice.pending = 0;
			if (engine.live_stats)
				engine.live_pub.input_delay(to);
			publish_delay_board(match);
			const auto text = fmt::format("{\"type\":\"input_delay_step\",\"boundary\":%u,\"role\":%u,\"from\":%u,\"to\":%u,\"lockstep\":%s}\n",
				index, match.peer.role, from, to, lockstep ? "true" : "false");
			match.peer.file.write(text.data(), text.size());
		}

		void observe_round_call()
		{
			if (match.peer.input_delay != 0 || match.peer.predict_fight_start || !lockstep)
				return;
			u32 scene = 0, pending = 0, counter = 0;
			const bool read = pbd::session_runtime::read_word(pbd::supported_game::scene_address, scene) &&
			                  pbd::session_runtime::read_word(pending_phase_address, pending) &&
			                  pbd::session_runtime::read_word(round_call_counter_address, counter);
			match.peer.round_start = read ? round_first_tick(index, scene, pending, counter, match.peer.round_start) : 0;
		}

		void assign_fight_tape()
		{
			// Before the anchor, publish only the current word: no future device sample may claim round one's frame zero.
			// Once known, queue the input script by its applied boundary rather than adding delay to its recorded coordinates.
			const bool anchored = pbd::fight_tape_at(match.peer.role, index).has_value();
			const u32 last = std::min<u32>(index + (anchored ? match.peer.input_delay : 0), static_cast<u32>(engine.extent()) - 1);
			const auto physical_word = engine.history.entry_sampled[index] ? engine.history.entry_sample[index] : row.raw[match.peer.role];
			for (u32 t = index; t <= last; ++t)
			{
				if (engine.history.live_fixed[t])
					continue;
				const auto scripted = pbd::fight_tape_at(match.peer.role, t);
				const auto word = scripted ? static_cast<u16>((u16{scripted->sample.digital1} << 8) | scripted->sample.digital2) : physical_word;
				engine.history.live_inputs[t] = filter_local_sample(word, t);
				engine.history.live_fixed[t] = 1;
			}
			match.peer.live.assigned_through = std::max(match.peer.live.assigned_through, last);
			match.peer.live.assigned_any = true;
		}

		// Lockstep queues the rule's lookahead plus transit time: tick t needs the word t + L before it can run.
		// Cap the transit allowance at 6 ticks during rounds and 30 in character select; fight delay stays unchanged.
		static constexpr u32 max_lockstep_delay = 6;
		static constexpr u32 max_select_delay = 30;

		static bool at_character_select() noexcept
		{
			u32 scene = 0, subscene = 0;
			return pbd::session_runtime::read_word(pbd::supported_game::scene_address, scene) &&
			       pbd::session_runtime::read_word(pbd::supported_game::subscene_address, subscene) &&
			       scene == 3u && subscene == 44u;
		}

		void adapt_lockstep_delay()
		{
			if (lockstep)
			{
				// Leaving character select starts a new phase, so its larger delay does not carry into the round intro.
				const bool select = at_character_select();
				if (!match.peer.lock_phase || match.peer.lock_at_select != select)
					match.peer.lock_delay = 0;
				match.peer.lock_at_select = select;
				u32 wanted = delay_here;
				if (match.peer.rtt.ring_count >= 8)
				{
					const u32 n = std::min<u32>(match.peer.rtt.ring_count, 32u);
					u32 smallest = ~u32{0};
					for (u32 k = 0; k < n; k++)
						smallest = std::min(smallest, match.peer.rtt.ring[(match.peer.rtt.ring_count - 1 - k) % match.peer.rtt.ring.size()]);
					wanted = std::clamp<u32>(static_cast<u32>(std::ceil((smallest / 2.0 + 8000.0) / frame_period_us)), 1u, select ? max_select_delay : max_lockstep_delay);
				}
				wanted += engine.throw_break.peer_lookahead[match.peer.role];
				match.peer.lock_delay = std::max(match.peer.lock_delay, wanted);
				delay_here = std::max(delay_here, match.peer.lock_delay);
			}
		}

		void fill_unassigned_inputs()
		{
			for (u32 t = match.peer.live.assigned_any ? match.peer.live.assigned_through + 1 : index; t < target && t < limit; t++)
			{
				if (engine.history.live_fixed[t])
					continue;
				engine.history.live_inputs[t] = newest;
				engine.history.live_fixed[t] = 1;
				match.peer.live.fills++;
				if (match.peer.input_trace)
					match.peer.input_trace->push({pbd::peer_input_trace::kind::fill, index, t, newest});
			}
		}

		void assign_sample()
		{
			if (target >= limit)
			{
				// No tick of the input script is left for this sample.
				how = "beyond_tape";
				match.peer.live.beyond_script++;
				for_tick = ~u32{0};
			}
			else if (!engine.history.live_fixed[target] && (!match.peer.live.assigned_any || target > match.peer.live.assigned_through))
			{
				if (bootstrap)
				{
					how = "bootstrap";
					match.peer.live.bootstrap_admitted++;
				}
				if (match.peer.live.edge_carry)
				{
					edge_carried = match.peer.live.edge_carry & ~sample & 0x0fff;
					sample |= edge_carried;
					match.peer.live.edge_carry = 0;
				}
				if (match.peer.live.released)
				{
					edge_deferred = match.peer.live.released & sample & ~edge_carried;
					sample &= ~edge_deferred;
					match.peer.live.edge_carry = edge_deferred;
					match.peer.live.released = 0;
					if (edge_deferred)
						match.peer.live.edges_deferred++;
				}
				engine.history.live_inputs[target] = sample;
				engine.history.live_fixed[target] = 1;
				match.peer.live.shrinking = 0;
			}
			else if (predicted && target < start)
			{
				// Dropped before the round: its tick is below X and already fixed. Buttons that went down here stay masked;
				// buttons of the newest fixed tick that went up here must not lose the edge of a re-press (peer.live.released).
				how = "predrop";
				match.peer.live.predrops++;
				for_tick = ~u32{0};
				if (physical != newest)
					match.peer.live.predrops_changed++;
				match.peer.live.suppress |= (physical & ~newest) & 0x0fff;
				match.peer.live.released = static_cast<u16>((match.peer.live.released | (newest & ~physical)) & 0x0fff);
			}
			else if (sample == newest)
			{
				how = "redundant";
				match.peer.live.redundant++;
				for_tick = ~u32{0};
			}
			else if (++match.peer.live.shrinking > 60)
			{
				how = "forced";
				match.peer.live.forced++;
				for_tick = ~u32{0};
			}
			else if (match.peer.live.assigned_any && match.peer.live.assigned_through + 1 < limit && !engine.history.live_fixed[match.peer.live.assigned_through + 1])
			{
				for_tick = match.peer.live.assigned_through + 1;
				engine.history.live_inputs[for_tick] = sample;
				engine.history.live_fixed[for_tick] = 1;
				how = "deferred";
				match.peer.live.deferred++;
			}
			else
			{
				how = "forced";
				match.peer.live.forced++;
				for_tick = ~u32{0};
			}
		}
	};
} // namespace pbd::session_runtime
