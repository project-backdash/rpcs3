// The tick each local sample is played on when the input delay changes with the phase of the fight.
#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_input_readiness.h"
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
		const match_pass& view;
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
			if (live.enabled && engine.rows.entry_sampled[index] && !engine.rows.entry_assigned[index])
			{
				engine.rows.entry_assigned.claim(index) = 1;
				physical = engine.rows.entry_sample[index];
				live.suppress &= physical; // a masked button is free again once it has been released
				sample = physical & ~live.suppress;
				if (sample != physical)
					live.suppressed_values++;
				newest = live.assigned_through ? engine.rows.live_inputs[*live.assigned_through] : u16{0};
				// Try local steps before reading this boundary's delay. Shared changes wait for the round call.
				if (match.delay_changes() && !match.peer.delay.choice.locked)
				{
					if (match.peer.delay.opponent_delay)
						apply_delay_step();
					else
						apply_round_delay();
				}
				if (match.peer.delay.input_delay == 0)
				{
					// Every sample up to this one has its tick or was dropped here, so none is left for entry_value() to merge.
					live.entry_consumed_through = index;
				}
				delay_here = match.peer.delay.input_delay;
				adapt_lockstep_delay();
				observe_round_call();
				// The shrink to D is finished BEFORE the predicted first actionable tick X: the start state's, or the one the
				// round call names.
				start = match.peer.predicts_fight_start() ? phase.fight_start : phase.round_start;
				predicted = start && index < start + 8 && engine.carried.last_fight_index < start &&
				            delay_here > match.peer.delay.input_delay && index + delay_here >= start;
				if (predicted)
					delay_here = match.peer.delay.input_delay;
				limit = static_cast<u32>(engine.rows.extent());
				target = index + delay_here;
				bootstrap = !live.assigned_through;

				for_tick = target;
				fill_unassigned_inputs();
				assign_sample();
				if (for_tick != ~u32{0} && for_tick > live.assigned_through)
					live.assigned_through = for_tick;
			}
		}

		// The round call: the pending phase during the round-call count names the update about to run, and the update
		// at round_call_updates is the first fight update.
		static constexpr u32 round_call_counter_address = game_address::round_call_counter;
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
				!view.read_pending_phase(phase))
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
			match.peer.file.write_line([&]
				{
					return pbd::transport_rows::round_delay(index, match.peer.role, match.peer.delay.input_delay);
				});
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
			const u32 from = match.peer.delay.input_delay, want = choice.target(from);
			// A throw escape still needs the fixed word L ticks ahead, even during lockstep.
			// Leave this choice on the board until both PCs can change L at a game start.
			if (want < engine.throw_break.peer_lookahead[match.peer.role])
				return;
			if (want == from)
			{
				choice.pending = 0;
				publish_delay_board(match);
				return;
			}
			const bool raise = want > from;
			if (!lockstep)
			{
				const bool settled = live.assigned_through && *live.assigned_through + 1 == index + from;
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
			match.peer.file.write_line([&]
				{
					return pbd::transport_rows::delay_step(index, match.peer.role, from, to, lockstep);
				});
		}

		// With no input delay the round call names the round's first fight tick ahead, read on lockstep boundaries
		// only; a wrong tick costs only this PC's own waits.
		void observe_round_call()
		{
			auto& phase = match.peer.phase;
			if (match.peer.delay.input_delay != 0 || match.peer.predicts_fight_start() || !lockstep)
				return;
			u32 scene = 0, pending = 0, counter = 0;
			const bool read = pbd::session_runtime::read_word(pbd::supported_game::scene_address, scene) &&
			                  view.read_pending_phase(pending) &&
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
			match.peer.live.assigned_through = std::max(match.peer.live.assigned_through.value_or(0), last);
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

		// A knockout may rest on a predicted word. Its correction brings the fight back, but words fixed for the longer queue
		// stay, so the queue grows only once every word up to the last fight step is known.
		bool fight_end_predicted() const
		{
			return index >= match.peer.window_begin && input_readiness{engine, match.peer}.first_unconfirmed(index) < engine.carried.last_fight_index;
		}

		void adapt_lockstep_delay()
		{
			auto& phase = match.peer.phase;
			if (lockstep && !fight_end_predicted())
			{
				// Leaving character select starts a new phase, so its larger delay does not carry into the round intro.
				using lockstep_phase = peer_state::phase_state::lockstep_phase;
				const bool select = at_character_select();
				const auto now = select ? lockstep_phase::select : lockstep_phase::other;
				if (std::exchange(phase.lock, now) != now)
					phase.lock_delay = 0;
				u32 wanted = delay_here;
				if (match.peer.rtt.ring_count >= match.peer.rtt.needed)
					wanted = std::clamp<u32>(static_cast<u32>(std::ceil((match.peer.rtt.smallest_recent() / 2.0 + 8000.0) / frame_period_us)), 1u,
						select ? max_select_delay : max_lockstep_delay);
				wanted += engine.throw_break.peer_lookahead[match.peer.role];
				phase.lock_delay = std::max(phase.lock_delay, wanted);
				delay_here = std::max(delay_here, phase.lock_delay);
			}
			else
				phase.lock = peer_state::phase_state::lockstep_phase::none;
		}

		void fill_unassigned_inputs()
		{
			auto& live = match.peer.live;
			for (u32 t = live.assigned_through ? *live.assigned_through + 1 : index; t < target && t < limit; t++)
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
			else if (!engine.rows.live_fixed[target] && target > live.assigned_through)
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
			// The queue is longer than the delay. A repeated word shortens it; a changed one takes the next free tick. The
			// queue grows by at most one tick per boundary, so this never makes it longer.
			else if (sample == newest)
			{
				live.redundant++;
				for_tick = ~u32{0};
			}
			else if (live.assigned_through && *live.assigned_through + 1 < limit && !engine.rows.live_fixed[*live.assigned_through + 1])
			{
				for_tick = *live.assigned_through + 1;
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

void pbd::session_runtime::peer_session::assign_phase_delay(u32 index, const update_sample& row, bool lockstep, const match_pass& view)
{
	phase_input_steps{*this, engine, match, index, row, lockstep, view}.run();
}

void pbd::session_runtime::peer_session::round_delay(u32 index, bool lockstep, const match_pass& view)
{
	using exchange = set_delay::round_exchange;
	static_assert(exchange::lead > 2 * (phase_input_steps::max_select_delay + throw_break::max_lookahead));
	static_assert(exchange::call_count + exchange::lead + peer_message::max_inputs < phase_input_steps::round_call_updates);
	auto& delay = match.peer.delay;
	auto& round = delay.round;
	// No second offer or application when a boundary is dispatched again. Keep sending the
	// immutable vote on resends of the carrier even after this PC has applied it.
	if (round.due(index))
		apply_delay_offer(index, round.local, round.remote.value_or(0));
	if (!lockstep || (!delay.samples.policy && !delay.opponent_delay) || !match.peer.live.enabled || pbd::fight_tape_enabled())
		return;
	// The first round already used the pre-battle barrier. The counter names one early lockstep
	// update in each later round, well before either PC can have sent the carrier input.
	u32 pending = 0, counter = 0, ordinal = 0, scene = 0;
	if (!view.read_pending_phase(pending) || pending != supported_game::battle_phase::round_call ||
		!read_word(game_address::round_call_counter, counter) || counter != exchange::call_count ||
		!read_word(game_address::round_ordinal, ordinal) || ordinal <= round.ordinal || ordinal > 8 ||
		!read_word(supported_game::scene_address, scene) || scene != supported_game::scene::round_play)
		return;
	const u32 carrier = exchange::carrier_at(index);
	const u32 predicted = match.peer.predicts_fight_start() ? match.peer.phase.fight_start : 0;
	if (!exchange::mandatory(carrier, engine.rows.extent(), engine.round_lifecycle, predicted, match.peer.prediction.arrival_delay) ||
		match.peer.live.assigned_through >= carrier || engine.rows.peer_remote_arrival[carrier] >= 0)
		return;
	round = {.ordinal = ordinal, .carrier = carrier, .local = delay_offer(false), .remote = std::nullopt};
}
