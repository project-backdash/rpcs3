#pragma once

namespace pbd::session_runtime
{
	struct peer_boundary_steps : tick_dispatch
	{
		bool& roll_trigger;
		bool lockstep = false, wait_counted = false, held = false, ahead_reported = false;
		bool stop_seen = false, emu_stopping = false, left_waiting = false, lobby_ended = false;
		u32 ahead0 = 0;
		u64 pause_credit = 0;
		double one_way_us = -1.0, sync_error = 0.0;
		session_clock::time_point hold_from{}, align_until{}, last_send{}, stop_read{};
		peer_boundary_steps(tick_dispatch& call, bool& trigger) : tick_dispatch(call), roll_trigger(trigger) {}
		bool run()
		{
			if (match.peer.enabled && !engine.reexecution.active && !engine.correction.clock.replaying)
			{
				if (auto_input_delay())
					return true;
				// Send the owned inputs, receive, hold (lockstep outside the window; backpressure inside it so a
				// correction never needs more than ring - 1 ticks), then correct from the earliest newly usable mismatch.
				lockstep = peer_lockstep(index);
				assign_phase_delay(lockstep);
				peer_send(index);
				if (lockstep && index < engine.history.lockstep_ticks.size())
					engine.history.lockstep_ticks[index] = 1;
				hold_from = session_clock::now();
				pause_credit = peer_pause_credit();
				sync_timing(hold_from, lockstep, one_way_us, sync_error);
				align_opening();
				wait_inputs();
				if (finish_peer_hold())
					return true;
				check_locked_lead();
				if (resolve_peer_inputs())
					return true;
			}
			return false;
		}

		void align_opening()
		{
			// Opening alignment uses the filtered symmetric error once per boundary, at least 16 boundaries apart.
			// Hold for two vblank periods because the game's banked semaphore can absorb one period.
			align_until = hold_from;
			if (lockstep && index < match.peer.window_begin && index >= engine.start_index + 8 && match.peer.sync.remote_adv_valid && match.peer.rtt.ring_count >= 8 &&
				sync_error > 0.6 && (!match.peer.sync.last_align || index >= match.peer.sync.last_align + 16))
			{
				align_until = hold_from + std::chrono::microseconds(33334);
				match.peer.sync.last_align = index;
				match.peer.sync.align_holds++;
				const auto text = fmt::format("{\"type\":\"align_hold\",\"boundary\":%u,\"error_milliticks\":%d}\n", index, static_cast<s32>(sync_error * 1000));
				match.peer.file.write(text.data(), text.size());
			}
		}

		void wait_inputs()
		{
			pbd::stall_metrics::scope measure_wait("peer_input_wait", index, lockstep, true, 200'000);
			last_send = hold_from;
			stop_read = hold_from;
			// The session's first ticks (the long first hold below) can wait for the other PC to finish loading; later holds
			// are pacing and draw nothing. Leave is offered there after 30 s, as at every other sync point.
			session_wait_modal waiting{session_wait_leave()};
			// A PC that sends one input at a time restarts each hold, but not the panel's clock or a Leave being held.
			waiting.from = hold_from - match.peer.stall.enter(index);
			waiting.leave_read = match.peer.stall.leave;
			const u32 limit = prediction_limit();
			for (;;)
			{
				peer_poll(index);
				if (match.peer.fault)
					break;
				// Confirmation includes every word an earlier row read ahead. A lockstep row also waits for all possible
				// lookahead sources because its battle update may open a new window after this boundary.
				const u32 u = peer_first_unconfirmed(index);
				observe_prediction(u);
				const bool want_current = wait_for_fresh_input();
				const bool aligning = session_clock::now() < align_until;
				// The segment barrier drained earlier player inputs. Loading phases inject zero on both ports, so
				// their physical button words cannot change execution and need not stall the guest before arriving.
				const bool neutral = engine.session.enabled && engine.neutral_at(index);
				const bool blocked = lockstep ? ((!neutral && !(u >= index && (engine.history.peer_remote_arrival[index] >= 0 || remote_left(index)) &&
																  peer_lookahead_arrived(index))) ||
													aligning) :
				                                (index - u >= limit || want_current);
				if (!blocked)
					break;
				if (!lockstep && index - u >= limit)
					match.peer.limit_waited = true;
				if (hold_and_poll(waiting))
					break;
			}
			match.peer.stall.leave = waiting.leave_read;
			if (held)
				match.peer.stall.add(session_clock::now() - hold_from);
			waiting.end();
		}

		// The frames this boundary may predict before it waits. A correction re-enters a boundary with the same index;
		// the limit is stepped once for it.
		u32 prediction_limit()
		{
			if (lockstep)
				return match.peer.max_prediction;
			if (match.peer.limit_at != index)
			{
				const bool nearer = match.peer.limit.nearer;
				// The link's one-way transit in frames; with no estimate yet, the nearer limit is the bound itself.
				const u32 link = one_way_us < 0 ? match.peer.max_prediction : static_cast<u32>(std::ceil(one_way_us / frame_period_us));
				match.peer.limit_now = pbd::prediction_limit::step(match.peer.limit, match.peer.sync.adv_valid, match.peer.sync.adv_ewma,
					match.peer.limit_waited, match.peer.delay, link, match.peer.max_prediction);
				match.peer.limit_at = index;
				match.peer.limit_waited = false;
				if (match.peer.limit.nearer != nearer)
				{
					const auto text = fmt::format("{\"type\":\"prediction_limit\",\"boundary\":%u,\"limit\":%u,\"lead_milliticks\":%d}\n",
						index, match.peer.limit_now, static_cast<s32>(match.peer.sync.adv_ewma * 1000));
					match.peer.file.write(text.data(), text.size());
				}
			}
			return match.peer.limit_now;
		}

		void observe_prediction(u32 u)
		{
			if (!ahead_reported)
			{
				// How many ticks this boundary would predict, AFTER the poll (datagrams the receive thread queued count).
				ahead_reported = true;
				ahead0 = index >= u ? index - u : 0;
				if (engine.live_stats)
					engine.live_pub.predicting(ahead0);
				if (!lockstep && index != match.peer.wait_corrected_at)
					match.peer.sync.wait_shallow_boundaries++;
			}
		}

		// A locked set: on rollback boundaries once the delay is in effect, the other seat's newest word must lead its newest
		// boundary by the agreed delay. A resend after a stalled confirmation can carry an older window for one boundary, so only
		// a lead short on two boundaries in a row counts. Counted only; the first is logged.
		void check_locked_lead()
		{
			if (!match.peer.delay_locked || lockstep || (match.peer.delay_auto && !match.peer.delay_applied) || match.peer.remote_newest < 0 ||
				!match.peer.sync.remote_boundary_us || match.peer.lead_checked == index)
				return;
			match.peer.lead_checked = index;
			const s64 lead = s64{match.peer.remote_newest} - s64{match.peer.sync.remote_boundary};
			if (lead >= s64{match.peer.input_delay})
			{
				match.peer.lead_short_run = 0;
				return;
			}
			if (++match.peer.lead_short_run < 2)
				return;
			if (!match.peer.lead_short++)
			{
				const auto text = fmt::format("{\"type\":\"peer_lead_short\",\"boundary\":%u,\"agreed\":%u,\"lead\":%d}\n", index,
					match.peer.input_delay, static_cast<s32>(lead));
				match.peer.file.write(text.data(), text.size());
			}
		}

		bool wait_for_fresh_input()
		{
			// With no input delay on the other seat its word belongs to this same boundary. Predict instead of spending its
			// frame budget waiting. With one shared delay that is this seat's; per seat it is the other's latest report.
			const u32 other = !match.peer.seat_delay     ? match.peer.input_delay :
			                  match.peer.remote_reported ? match.peer.remote_reported - 1 :
			                                               match.peer.opponent_delay;
			if (other == 0)
				return false;
			bool want_current = match.peer.wait_ns && engine.history.peer_remote_arrival[index] < 0 &&
			                    session_clock::now() - hold_from < std::chrono::nanoseconds(match.peer.wait_ns);
			// Newer inputs shorten prediction even when this tick's input cannot arrive yet.
			// Arrival-phase filtering waits only when the expected datagram and its 3 ms allowance fit the remaining budget.
			if (want_current && !lockstep && one_way_us >= 0 && match.peer.sync.remote_boundary_us)
			{
				const auto now_tp = session_clock::now();
				const u64 t_us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now_tp.time_since_epoch()).count());
				// Repeat the arrival phase across lost datagrams. A fresh arrival resets the phase to zero;
				// only a stamp at least one period old can represent a late datagram.
				const u64 since = t_us - match.peer.sync.remote_boundary_us;
				const u64 phase = since % frame_period_us;
				const u64 until = (since >= frame_period_us && phase <= 3000) ? 0 : frame_period_us - phase;
				const u64 spent = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now_tp - hold_from).count());
				const u64 budget = match.peer.wait_ns / 1000;
				want_current = spent < budget && until + 3000 <= budget - spent;
			}
			// A peer running behind needs the frame time for catch-up instead of waiting for fresher input.
			if (want_current && !lockstep && sync_error <= -0.3)
				want_current = false;
			if (want_current && !lockstep)
			{
				// Reserve frame time for a pending correction and skip a second wait after it re-executes this boundary.
				bool pending = index == match.peer.wait_corrected_at;
				for (u32 t = match.peer.scan_from; t < index && !pending; t++)
					pending = (peer_usable(t, index) && engine.sample_at(t).raw[1 - match.peer.role] != engine.history.peer_remote_value[t]) ||
					          peer_lookahead_wrong(t, index);
				if (pending)
				{
					want_current = false;
					if (!wait_counted)
					{
						match.peer.wait_skipped++;
						wait_counted = true;
					}
				}
			}

			return want_current;
		}

		bool hold_and_poll(session_wait_modal& waiting)
		{
			if (lobby_wait_end())
			{
				lobby_ended = true;
				return true;
			}
			if (!held)
			{
				held = true;
				match.peer.holds++;
				engine.correction.peer_held_index = index;
				vm::temporary_unlock(ppu);
			}
			// A PC still heard can hold the game as surely as a lost one, by sending no inputs.
			const auto now = session_clock::now();
			const auto frame = now - hold_from;
			const bool away = index <= match.peer.window_begin || match.peer.link.recovery.traffic().recovering;
			const bool shown = (away && frame >= pbd::session_wait::show_after) || pbd::session_wait::input_stall::shows(frame, now - waiting.from);
			if (shown && waiting.poll())
			{
				left_waiting = true;
				return true;
			}
			// Authenticated sets use the absolute 90 s blocked-wait lease. This hold ends after 300 s before the window start, 60 s after.
			if (peer_wait_expired(hold_from, index <= match.peer.window_begin ? 300 : 60, pause_credit))
			{
				if (!match.peer.fault)
					match.peer.fault = "peer_hold_timeout";
				return true;
			}
			// Graceful player stop while holding (the other peer stopped first and sends nothing more): read on the clock
			// (stop_file_written), and the session ends exactly as the row-completed stop check ends it.
			if (stop_file_written(stop_read))
			{
				stop_seen = true;
				return true;
			}
			if (engine.session.pending_end != collecting)
			{
				stop_seen = true;
				return true;
			}
			if (pbd_emulation_stopping(ppu))
			{
				emu_stopping = true;
				return true;
			}
			if (session_clock::now() - last_send > std::chrono::milliseconds(10))
			{
				peer_send(index);
				last_send = session_clock::now();
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));

			return false;
		}

		bool finish_peer_hold()
		{
			if (held)
			{
				const u64 held_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - hold_from).count();
				match.peer.hold_ns += held_ns;
				if (!lockstep)
					engine.match_summary.hold(held_ns);
				const auto text = fmt::format("{\"type\":\"hold\",\"boundary\":%u,\"lockstep\":%s,\"ns\":%u,\"ahead0\":%u,\"deep\":false}\n", index, json_bool(lockstep), held_ns, ahead0);
				match.peer.file.write(text.data(), text.size());
			}
			if (lobby_ended)
				return true;
			if (emu_stopping)
			{
				pbd_session_log.warning("Emulation stopped while holding at boundary %u.", index);
				finish(emulation_stopped);
				return true;
			}
			if (left_waiting)
			{
				leave_session_wait(index);
				return true;
			}
			if (stop_seen)
			{
				pbd_session_log.warning("Stop seen while holding at boundary %u: session ended by the player.", index);
				finish(engine.session.pending_end != collecting ? engine.session.pending_end : user_stopped);
				return true;
			}
			if (match.peer.fault)
			{
				fail(match.peer.fault);
				return true;
			}

			return false;
		}

		bool resolve_peer_inputs()
		{
			const u32 u = peer_first_unconfirmed(index);
			u32 m = index;
			for (u32 t = match.peer.scan_from; t < index; t++)
			{
				// A word the remote fighter read ahead is checked whether or not the row's own word has arrived.
				if (peer_lookahead_wrong(t, index))
				{
					m = t;
					break;
				}
				if (!peer_usable(t, index))
					continue;
				if (engine.session.enabled && engine.neutral_at(t))
				{
					// Only unpublished rows remain in this scan. Retain the arrived transport word for recording;
					// the game consumed neutral regardless of that word, so there is no misprediction to replay.
					engine.sample_at(t).raw[1 - match.peer.role] = engine.history.peer_remote_value[t];
				}
				else if (engine.sample_at(t).raw[1 - match.peer.role] != engine.history.peer_remote_value[t])
				{
					m = t;
					break;
				}
			}
			if (m < index)
			{
				if (index - m >= engine.checkpoint.ring.size() || index - m > engine.correction.clock.replay_counts.size())
				{
					fail("peer_correction_beyond_ring");
					return true;
				}
				roll_trigger = true;
				engine.correction.at = index;
				engine.correction.depth = index - m;
				engine.correction.all_known = phase_lockstep(index);
				engine.correction.phase = 0;
				engine.correction.clock.mismatches = 0;
				match.peer.corrections++;
				match.peer.wait_corrected_at = index;
				// A row below m kept its words, but it is final only where it is confirmed: its own word or a word read ahead may
				// still be predicted.
				publish_through(std::min(m, u));
			}
			else
			{
				// Every usable tick executed with its received remote value: confirm and publish them.
				match.peer.scan_from = u;
				if (u > 0)
					match.peer.confirmed = static_cast<s32>(u - 1);
				publish_through(u);
				if (check_confirmed_hashes())
					return true;
				row.raw[1 - match.peer.role] = peer_remote_for(index, index);
			}

			return false;
		}

		bool check_confirmed_hashes()
		{
			// Hashes received earlier for ticks confirmed by now, checked in tick order.
			for (s32 t = match.peer.hash_checked + 1; t <= match.peer.confirmed; t++)
			{
				const u32 slot = static_cast<u32>(t) % match.peer.pending_hash_tick.size();
				if (match.peer.pending_hash_tick[slot] != static_cast<u32>(t) + 1u)
					continue;
				const bool equal = record_confirmed_hash(index, t, match.peer.pending_hash[slot], true);
				if (!equal)
				{
					fail("peer_confirmed_state_mismatch");
					return true;
				}
			}

			return false;
		}
	};
} // namespace pbd::session_runtime
