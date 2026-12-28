#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/core/peer/pbd_transport_rows.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"

pbd::session_runtime::peer_boundary_steps::peer_boundary_steps(tick_dispatch& call, bool& trigger)
	: tick_call(call.this_tick()), peer(call.peer()), confirmed(call.confirmed()), replay_vblank(call.playback.replay.vblank), roll_trigger(trigger)
{
}

bool pbd::session_runtime::peer_boundary_steps::run()
{
	if (!match.peer.enabled || engine.reexecution.active() || engine.correction.window.open())
		return false;
	if (auto_input_delay())
		return true;
	// Send the owned inputs, receive, hold (lockstep outside the window; backpressure inside it so a
	// correction never needs more than ring - 1 ticks), then correct from the earliest newly usable mismatch.
	lockstep = readiness().lockstep(index);
	peer.assign_phase_delay(index, row, lockstep);
	peer.send(index);
	if (lockstep && index < engine.rows.lockstep_ticks.size())
		engine.rows.lockstep_ticks.claim(index) = 1;
	hold_from = session_clock::now();
	pause_credit = peer.pause_credit();
	sync_timing();
	align_opening();
	wait_inputs();
	if (finish_peer_hold())
		return true;
	check_locked_lead();
	return resolve_peer_inputs();
}

void pbd::session_runtime::peer_boundary_steps::align_opening()
{
	// Opening alignment uses the filtered symmetric error once per boundary.
	align_until = hold_from;
	if (lockstep && index < match.peer.window_begin && index >= time_sync::align_first && match.peer.sync.remote_adv_valid &&
		match.peer.rtt.ring_count >= match.peer.rtt.needed && sync_error > time_sync::align_error &&
		(!match.peer.sync.last_align || index >= match.peer.sync.last_align + time_sync::align_gap))
	{
		align_until = hold_from + std::chrono::microseconds(time_sync::align_wait_us);
		match.peer.sync.last_align = index;
		match.peer.sync.align_holds++;
		const auto text = pbd::json::object_writer{}
		                      .string("type", "align_hold")
		                      .integer("boundary", index)
		                      .integer("error_milliticks", static_cast<s32>(sync_error * 1000))
		                      .line();
		match.peer.file.write(text.data(), text.size());
	}
}

void pbd::session_runtime::peer_boundary_steps::wait_inputs()
{
	pbd::stall_metrics::scope measure_wait("peer_input_wait", index, lockstep, true, 200'000);
	last_send = hold_from;
	// The session's first ticks (the long first hold below) can wait for the other PC to finish loading; later holds
	// are pacing and draw nothing. Leave is offered there after 30 s, as at every other sync point.
	session_wait_modal waiting{peer.lobby.session_wait_leave()};
	// A PC that sends one input at a time restarts each hold, but not the panel's clock or a Leave being held.
	waiting.from = hold_from - match.peer.prediction.stall.enter(index);
	waiting.leave_read = match.peer.prediction.stall.leave;
	const u32 limit = prediction_limit();
	for (;;)
	{
		peer.poll(index);
		if (match.peer.fault)
			break;
		// Confirmation includes every word an earlier row read ahead. A lockstep row also waits for all possible
		// lookahead sources because its battle update may open a new window after this boundary.
		const u32 u = readiness().first_unconfirmed(index);
		observe_prediction(u);
		const bool want_current = wait_for_fresh_input();
		const bool aligning = session_clock::now() < align_until;
		// The segment barrier drained earlier player inputs. Loading phases inject zero on both ports, so
		// their physical button words cannot change execution and need not stall the guest before arriving.
		const bool neutral = engine.session.enabled && engine.rows.neutral_at(index);
		const bool blocked = lockstep ? ((!neutral && !(u >= index && (engine.rows.peer_remote_arrival[index] >= 0 || readiness().remote_left(index)) &&
														  readiness().lookahead_arrived(index))) ||
											aligning) :
		                                (index - u >= limit || want_current);
		if (!blocked)
			break;
		if (!lockstep && index - u >= limit)
			match.peer.prediction.limit_waited = true;
		if (hold_and_poll(waiting))
			break;
	}
	match.peer.prediction.stall.leave = waiting.leave_read;
	if (held)
		match.peer.prediction.stall.add(session_clock::now() - hold_from);
	waiting.end();
}

// The frames this boundary may predict before it waits. A correction re-enters a boundary with the same index;
// the limit is stepped once for it.
u32 pbd::session_runtime::peer_boundary_steps::prediction_limit()
{
	if (lockstep)
		return match.peer.prediction.max_prediction;
	if (match.peer.prediction.limit_at != index)
	{
		const bool nearer = match.peer.prediction.limit.nearer;
		// The link's one-way transit in frames; with no estimate yet, the nearer limit is the bound itself.
		const u32 link = one_way_us < 0 ? match.peer.prediction.max_prediction : static_cast<u32>(std::ceil(one_way_us / frame_period_us));
		match.peer.prediction.limit_now = pbd::prediction_limit::step(match.peer.prediction.limit, match.peer.sync.adv_valid, match.peer.sync.adv_ewma,
			match.peer.prediction.limit_waited, match.peer.prediction.arrival_delay, link, match.peer.prediction.max_prediction);
		match.peer.prediction.limit_at = index;
		match.peer.prediction.limit_waited = false;
		if (match.peer.prediction.limit.nearer != nearer)
		{
			const auto text = pbd::json::object_writer{}
			                      .string("type", "prediction_limit")
			                      .integer("boundary", index)
			                      .integer("limit", match.peer.prediction.limit_now)
			                      .integer("lead_milliticks", static_cast<s32>(match.peer.sync.adv_ewma * 1000))
			                      .line();
			match.peer.file.write(text.data(), text.size());
		}
	}
	return match.peer.prediction.limit_now;
}

void pbd::session_runtime::peer_boundary_steps::observe_prediction(u32 u)
{
	if (!ahead_reported)
	{
		// How many ticks this boundary would predict, AFTER the poll (datagrams the receive thread queued count).
		ahead_reported = true;
		ahead0 = index >= u ? index - u : 0;
		if (!lockstep && index != match.peer.prediction.wait_corrected_at)
			match.peer.sync.wait_shallow_boundaries++;
	}
}

// A locked set: on rollback boundaries once the delay is in effect, the other seat's newest word must lead its newest
// boundary by the agreed delay. A resend after a stalled confirmation can carry an older window for one boundary, so only
// a lead short on two boundaries in a row counts. Counted only; the first is logged.
void pbd::session_runtime::peer_boundary_steps::check_locked_lead()
{
	if (!match.peer.delay.locked || lockstep || (match.peer.delay.automatic && !match.peer.delay.applied) || match.peer.confirmation.remote_newest < 0 ||
		!match.peer.sync.remote_boundary_us || match.peer.delay.lead_checked == index)
		return;
	match.peer.delay.lead_checked = index;
	const s64 lead = s64{match.peer.confirmation.remote_newest} - s64{match.peer.sync.remote_boundary};
	if (lead >= s64{match.peer.delay.input_delay})
	{
		match.peer.delay.lead_short_run = 0;
		return;
	}
	if (++match.peer.delay.lead_short_run < 2)
		return;
	if (!match.peer.delay.lead_short++)
	{
		const auto text = pbd::json::object_writer{}
		                      .string("type", "peer_lead_short")
		                      .integer("boundary", index)
		                      .integer("agreed", match.peer.delay.input_delay)
		                      .integer("lead", static_cast<s32>(lead))
		                      .line();
		match.peer.file.write(text.data(), text.size());
	}
}

bool pbd::session_runtime::peer_boundary_steps::wait_for_fresh_input()
{
	// With no input delay on the other seat its word belongs to this same boundary. Predict instead of spending its
	// frame budget waiting. With one shared delay that is this seat's; per seat it is the other's latest report.
	const u32 other = !match.peer.delay.per_seat       ? match.peer.delay.input_delay :
	                  match.peer.delay.remote_reported ? match.peer.delay.remote_reported - 1 :
	                                                     match.peer.delay.opponent_delay;
	if (other == 0)
		return false;
	bool want_current = match.peer.prediction.wait_ns && engine.rows.peer_remote_arrival[index] < 0 &&
	                    session_clock::now() - hold_from < std::chrono::nanoseconds(match.peer.prediction.wait_ns);
	// Newer inputs shorten prediction even when this tick's input cannot arrive yet.
	// Arrival-phase filtering waits only when the expected datagram and its slack fit the remaining budget.
	if (want_current && !lockstep && one_way_us >= 0 && match.peer.sync.remote_boundary_us)
	{
		const auto now_tp = session_clock::now();
		const u64 t_us = session_us(now_tp);
		// Repeat the arrival phase across lost datagrams. A fresh arrival resets the phase to zero;
		// only a stamp at least one period old can represent a late datagram.
		const u64 since = t_us - match.peer.sync.remote_boundary_us;
		const u64 phase = since % frame_period_us;
		const u64 until = (since >= frame_period_us && phase <= fresh_input::arrival_slack_us) ? 0 : frame_period_us - phase;
		const u64 spent = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now_tp - hold_from).count());
		const u64 budget = match.peer.prediction.wait_ns / 1000;
		want_current = spent < budget && until + fresh_input::arrival_slack_us <= budget - spent;
	}
	// A peer running behind needs the frame time for catch-up instead of waiting for fresher input.
	if (want_current && !lockstep && sync_error <= fresh_input::behind_error)
		want_current = false;
	if (want_current && !lockstep)
	{
		// Reserve frame time for a pending correction and skip a second wait after it re-executes this boundary.
		// A word that has just arrived for a neutral row counts too: resolve_peer_inputs has not kept it yet.
		const auto none_settled = [](u32)
		{
			return false;
		};
		if (index == match.peer.prediction.wait_corrected_at || readiness().first_mispredicted(index, index, none_settled) < index)
		{
			want_current = false;
			if (!wait_counted)
			{
				match.peer.prediction.wait_skipped++;
				wait_counted = true;
			}
		}
	}

	return want_current;
}

bool pbd::session_runtime::peer_boundary_steps::hold_and_poll(session_wait_modal& waiting)
{
	if (peer.lobby.wait_end())
	{
		lobby_ended = true;
		return true;
	}
	if (!held)
	{
		held = true;
		match.peer.prediction.holds++;
		match.peer.prediction.held_at = index;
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
	// Authenticated sets use the absolute 90 s blocked-wait lease instead of these limits.
	if (peer.wait_expired(hold_from, index <= match.peer.window_begin ? peer_hold::opening_limit_s : peer_hold::limit_s, pause_credit))
	{
		if (!match.peer.fault)
			match.peer.fault = "peer_hold_timeout";
		return true;
	}
	// Graceful player stop while holding (the other peer stopped first and sends nothing more): the session ends exactly
	// as the row-completed stop check ends it.
	if (engine.stop_file.written())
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
	if (session_clock::now() - last_send > std::chrono::milliseconds(peer_hold::resend_ms))
	{
		peer.send(index);
		last_send = session_clock::now();
	}
	sleep_unlocked(ppu, std::chrono::milliseconds(1));

	return false;
}

bool pbd::session_runtime::peer_boundary_steps::finish_peer_hold()
{
	if (held)
	{
		const u64 held_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - hold_from).count();
		match.peer.prediction.hold_ns += held_ns;
		if (!lockstep)
			engine.match_summary.hold(held_ns);
		// This only puts five numbers into a text in memory. The log's own thread writes it to the disk.
		const auto text = pbd::transport_rows::hold(index, lockstep, held_ns, ahead0);
		match.peer.file.write(text.data(), text.size());
	}
	if (lobby_ended)
	{
		// The other PC may have ended the set for a difference that this PC has read too: it is recorded here as well.
		peer.states().decide();
		return true;
	}
	if (emu_stopping)
	{
		pbd_session_log.warning("Emulation stopped while holding at boundary %u.", index);
		finish(emulation_stopped);
		return true;
	}
	if (left_waiting)
	{
		peer.lobby.leave_session_wait(index);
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

bool pbd::session_runtime::peer_boundary_steps::resolve_peer_inputs()
{
	const u32 u = readiness().first_unconfirmed(index);
	// Only unpublished rows remain in this scan.
	const u32 m = readiness().first_mispredicted(index, index, [this](u32 t)
		{
			return keep_neutral_word(engine.rows, engine.session, match.peer.role, t);
		});
	if (m < index)
	{
		if (index - m >= engine.checkpoint.ring.size())
		{
			fail("peer_correction_beyond_ring");
			return true;
		}
		roll_trigger = true;
		engine.correction.window.aim(index, index - m, readiness().phase_lockstep(index));
		match.peer.prediction.corrections++;
		match.peer.prediction.wait_corrected_at = index;
		// A row below m kept its words, but it is final only where it is confirmed: its own word or a word read ahead may
		// still be predicted.
		confirmed.publish_through(std::min(m, u));
	}
	else
	{
		// Every usable tick executed with its received remote value: confirm and publish them.
		match.peer.confirmation.scan_from = u;
		if (u > 0)
			match.peer.confirmation.confirmed = static_cast<s32>(u - 1);
		confirmed.publish_through(u);
		if (check_confirmed_hashes())
			return true;
		row.raw[1 - match.peer.role] = readiness().remote_word(index, index);
	}

	return false;
}

bool pbd::session_runtime::peer_boundary_steps::check_confirmed_hashes()
{
	peer.states().take_waiting(index, match.peer.confirmation.confirmed);
	if (!peer.states().decide())
	{
		fail("peer_confirmed_state_mismatch");
		return true;
	}

	peer.states().stop_waiting();
	return false;
}
