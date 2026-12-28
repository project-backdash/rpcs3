// The tick each local sample is played on when the input delay changes with the phase of the fight.
#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_session.h"
#include "Emu/PBD/core/peer/pbd_transport_rows.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

namespace pbd::session_runtime
{
	struct phase_input_steps
	{
		peer_session& peer;
		rollback_engine& engine;
		peer_match& match;
		const u32 index;
		const update_sample& row;
		const bool lockstep;
		bool predicted = false, bootstrap = false;
		u32 delay_here = 0, limit = 0, target = 0, for_tick = 0, start = 0;
		u16 physical = 0, sample = 0, newest = 0;

		void run()
		{
			auto& live = match.peer.live;
			auto& phase = match.peer.phase;
			if (live.enabled && pbd::fight_tape_enabled())
			{
				assign_fight_tape();
				return;
			}
			// Phase delay: fix the tick this boundary's entry sample feeds before the boundary's datagram goes out;
			// each sample is placed once.
			if (live.enabled && phase.delay_on && engine.rows.entry_sampled[index] && !engine.rows.entry_assigned[index])
			{
				engine.rows.entry_assigned.claim(index) = 1;
				physical = engine.rows.entry_sample[index];
				live.suppress &= physical; // a masked button is free again once it has been released
				sample = physical & ~live.suppress;
				if (sample != physical)
					live.suppressed_values++;
				newest = live.assigned_any ? engine.rows.live_inputs[live.assigned_through] : u16{0};
				// A change takes effect before this boundary's delay is read: per seat at once, otherwise at the round call.
				if (match.delay_changes() && !match.peer.delay.locked)
				{
					if (match.peer.delay.per_seat)
						apply_delay_step();
					else
						apply_round_delay();
				}
				if (match.peer.delay.input_delay == 0)
				{
					// Every sample up to this one has its tick or was dropped here, so none is left for entry_value() to merge.
					live.entry_consumed_through = index;
					live.entry_consumed_any = true;
				}
				delay_here = match.peer.delay.input_delay;
				adapt_lockstep_delay();
				phase.lock_phase = lockstep;
				observe_round_call();
				// The shrink to D is finished BEFORE the predicted first actionable tick X: the start state's, or the one the
				// round call names.
				start = phase.predict_fight_start ? phase.fight_start : phase.round_start;
				predicted = start && index < start + 8 && engine.carried.last_fight_index < start &&
				            delay_here > match.peer.delay.input_delay && index + delay_here >= start;
				if (predicted)
					delay_here = match.peer.delay.input_delay;
				limit = static_cast<u32>(engine.rows.extent());
				target = index + delay_here;
				bootstrap = live.bootstrap_sample && !live.assigned_any;

				for_tick = target;
				fill_unassigned_inputs();
				assign_sample();
				if (for_tick != ~u32{0} && (!live.assigned_any || for_tick > live.assigned_through))
				{
					live.assigned_through = for_tick;
					live.assigned_any = true;
				}
			}
		}

		// The round call: the pending phase during the round-call count names the update about to run, and the update
		// at round_call_updates is the first fight update.
		static constexpr u32 pending_phase_address = game_address::pending_phase, round_call_counter_address = game_address::round_call_counter;
		static constexpr u32 round_call_updates = 169;

		// The tick whose update is the round's first fight update, from the words read at boundary `at`; 0 while no round
		// call is in sight. `known` stands once the fight phase is pending.
		static constexpr u32 round_first_tick(u32 at, u32 scene, u32 pending, u32 counter, u32 known) noexcept
		{
			if (scene != pbd::supported_game::scene::round_play)
				return 0;
			if (pending == pbd::supported_game::battle_phase::round_call && counter <= round_call_updates)
				return at + (round_call_updates - counter);
			return pending == pbd::supported_game::battle_phase::fight ? known : 0;
		}

		void apply_round_delay()
		{
			// The lockstep round call precedes actionable inputs. Let the ordinary phase transition
			// fill or shrink the local queue, keeping every previously published tick fixed.
			u32 scene = 0, phase = 0;
			if (!lockstep || !pbd::session_runtime::read_word(pbd::supported_game::scene_address, scene) ||
				!pbd::session_runtime::read_word(pending_phase_address, phase))
				return;
			if (!match.peer.delay.choice.round(
					scene == pbd::supported_game::scene::round_play && phase == pbd::supported_game::battle_phase::round_call, match.peer.delay.input_delay))
				return;
			if (engine.live_stats)
			{
				engine.live_pub.input_delay(match.peer.delay.input_delay);
				engine.live_pub.next_delay(0);
			}
			publish_delay_board(match);
			const auto text = pbd::transport_rows::round_delay(index, match.peer.role, match.peer.delay.input_delay);
			match.peer.file.write(text.data(), text.size());
		}

		// Per-seat delay: a change lands one frame per boundary, where it moves no fixed word and stretches no press. A raise
		// fills one tick with the newest fixed word, so it waits for a sample equal to that word with no carried or released
		// edge pending; a lower waits until the queue sits at the current lead, so its sample either repeats a fixed frame and
		// is dropped or keeps the old lead until the next repeat. A lockstep boundary queues its own larger lead, so there
		// only D moves.
		void apply_delay_step()
		{
			auto& live = match.peer.live;
			auto& choice = match.peer.delay.choice;
			if (!choice.pending)
				return;
			const u32 from = match.peer.delay.input_delay, want = std::max(choice.pending - 1, choice.floor);
			if (want == from)
			{
				choice.pending = 0;
				publish_delay_board(match);
				return;
			}
			const bool raise = want > from;
			if (!lockstep)
			{
				const bool settled = live.assigned_any && live.assigned_through + 1 == index + from;
				if (raise ? sample != newest || live.edge_carry || live.released : !settled)
					return;
			}
			const u32 to = raise ? from + 1 : from - 1;
			match.peer.delay.input_delay = to;
			match.peer.delay.steps++;
			engine.match_summary.delay_step(from, to);
			if (to == want)
				choice.pending = 0;
			if (engine.live_stats)
				engine.live_pub.input_delay(to);
			publish_delay_board(match);
			const auto text = pbd::transport_rows::delay_step(index, match.peer.role, from, to, lockstep);
			match.peer.file.write(text.data(), text.size());
		}

		// With no input delay the round call names the round's first fight tick ahead, read on lockstep boundaries
		// only; a wrong tick costs only this PC's own waits.
		void observe_round_call()
		{
			auto& phase = match.peer.phase;
			if (match.peer.delay.input_delay != 0 || phase.predict_fight_start || !lockstep)
				return;
			u32 scene = 0, pending = 0, counter = 0;
			const bool read = pbd::session_runtime::read_word(pbd::supported_game::scene_address, scene) &&
			                  pbd::session_runtime::read_word(pending_phase_address, pending) &&
			                  pbd::session_runtime::read_word(round_call_counter_address, counter);
			phase.round_start = read ? round_first_tick(index, scene, pending, counter, phase.round_start) : 0;
		}

		void assign_fight_tape()
		{
			// Before the anchor, publish only the current word: no future device sample may claim round one's frame zero.
			// Once known, queue the input script by its applied boundary rather than adding delay to its recorded coordinates.
			const bool anchored = pbd::fight_tape_at(match.peer.role, index).has_value();
			const u32 last = std::min<u32>(index + (anchored ? match.peer.delay.input_delay : 0), static_cast<u32>(engine.rows.extent()) - 1);
			const auto physical_word = engine.rows.entry_sampled[index] ? engine.rows.entry_sample[index] : row.raw[match.peer.role];
			for (u32 t = index; t <= last; ++t)
			{
				if (engine.rows.live_fixed[t])
					continue;
				const auto scripted = pbd::fight_tape_at(match.peer.role, t);
				const auto word = scripted ? static_cast<u16>((u16{scripted->sample.digital1} << 8) | scripted->sample.digital2) : physical_word;
				engine.rows.live_inputs.claim(t) = peer.filter_local_sample(word, t);
				engine.rows.live_fixed.claim(t) = 1;
			}
			match.peer.live.assigned_through = std::max(match.peer.live.assigned_through, last);
			match.peer.live.assigned_any = true;
		}

		// Lockstep queues the rule's lookahead plus transit time: tick t needs the word t + L before it can run.
		// Cap the transit allowance at 6 ticks during rounds and 30 in character select; fight delay stays unchanged.
		static constexpr u32 max_lockstep_delay = 6;
		static constexpr u32 max_select_delay = 30;
		static_assert(max_select_delay + pbd::throw_break::max_lookahead < peer_state::confirmation_state::pending_hash_window,
			"the other PC's state is refused before this PC reaches its tick");

		static bool at_character_select() noexcept
		{
			u32 scene = 0, subscene = 0;
			return pbd::session_runtime::read_word(pbd::supported_game::scene_address, scene) &&
			       pbd::session_runtime::read_word(pbd::supported_game::subscene_address, subscene) &&
			       scene == pbd::supported_game::scene::character_select && subscene == pbd::supported_game::scene::nothing_pending;
		}

		void adapt_lockstep_delay()
		{
			auto& phase = match.peer.phase;
			if (lockstep)
			{
				// Leaving character select starts a new phase, so its larger delay does not carry into the round intro.
				const bool select = at_character_select();
				if (!phase.lock_phase || phase.lock_at_select != select)
					phase.lock_delay = 0;
				phase.lock_at_select = select;
				u32 wanted = delay_here;
				if (match.peer.rtt.ring_count >= match.peer.rtt.needed)
					wanted = std::clamp<u32>(static_cast<u32>(std::ceil((match.peer.rtt.smallest_recent() / 2.0 + 8000.0) / frame_period_us)), 1u,
						select ? max_select_delay : max_lockstep_delay);
				wanted += engine.throw_break.peer_lookahead[match.peer.role];
				phase.lock_delay = std::max(phase.lock_delay, wanted);
				delay_here = std::max(delay_here, phase.lock_delay);
			}
		}

		void fill_unassigned_inputs()
		{
			auto& live = match.peer.live;
			for (u32 t = live.assigned_any ? live.assigned_through + 1 : index; t < target && t < limit; t++)
			{
				if (engine.rows.live_fixed[t])
					continue;
				engine.rows.live_inputs.claim(t) = newest;
				engine.rows.live_fixed.claim(t) = 1;
				live.fills++;
			}
		}

		void assign_sample()
		{
			auto& live = match.peer.live;
			if (target >= limit)
			{
				// No tick of the input script is left for this sample.
				live.beyond_script++;
				for_tick = ~u32{0};
			}
			else if (!engine.rows.live_fixed[target] && (!live.assigned_any || target > live.assigned_through))
			{
				if (bootstrap)
					live.bootstrap_admitted++;
				u16 edge_carried = 0;
				if (live.edge_carry)
				{
					edge_carried = live.edge_carry & ~sample & pad_bits::buttons;
					sample |= edge_carried;
					live.edge_carry = 0;
				}
				if (live.released)
				{
					const u16 edge_deferred = live.released & sample & ~edge_carried;
					sample &= ~edge_deferred;
					live.edge_carry = edge_deferred;
					live.released = 0;
					if (edge_deferred)
						live.edges_deferred++;
				}
				engine.rows.live_inputs.claim(target) = sample;
				engine.rows.live_fixed.claim(target) = 1;
				live.shrinking = 0;
			}
			else if (predicted && target < start)
			{
				// Dropped before the round: its tick is below X and already fixed. Buttons that went down here stay masked;
				// buttons of the newest fixed tick that went up here must not lose the edge of a re-press (peer.live.released).
				live.predrops++;
				for_tick = ~u32{0};
				if (physical != newest)
					live.predrops_changed++;
				live.suppress |= (physical & ~newest) & pad_bits::buttons;
				live.released = static_cast<u16>((live.released | (newest & ~physical)) & pad_bits::buttons);
			}
			else if (sample == newest)
			{
				live.redundant++;
				for_tick = ~u32{0};
			}
			else if (++live.shrinking > 60)
			{
				live.forced++;
				for_tick = ~u32{0};
			}
			else if (live.assigned_any && live.assigned_through + 1 < limit && !engine.rows.live_fixed[live.assigned_through + 1])
			{
				for_tick = live.assigned_through + 1;
				engine.rows.live_inputs.claim(for_tick) = sample;
				engine.rows.live_fixed.claim(for_tick) = 1;
				live.deferred++;
			}
			else
			{
				live.forced++;
				for_tick = ~u32{0};
			}
		}
	};
} // namespace pbd::session_runtime

void pbd::session_runtime::peer_session::assign_phase_delay(u32 index, const update_sample& row, bool lockstep)
{
	phase_input_steps{*this, engine, match, index, row, lockstep}.run();
}
