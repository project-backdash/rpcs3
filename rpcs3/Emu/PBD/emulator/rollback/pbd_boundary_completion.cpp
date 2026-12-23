#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"

void pbd::session_runtime::boundary::complete_corrected_row(update_sample& row)
{
	write_corrected_row(row);
	if (engine.host_timing.enabled && row.completed)
		engine.host_timing.replayed_ticks++;
	if (row.completed && engine.reexecution.index + 1 < engine.correction.at)
	{
		engine.reexecution.index++;
		engine.sample_at(engine.reexecution.index) = {}; // Provisional row replaced by the next corrected execution.
	}
	else
	{
		// The whole window is now authoritative: publish it. Replay of the last window tick stays
		// active until boundary T closes it.
		engine.reexecution.active = false;
		diagnostic_hooks::replay_timing(engine, false);
		engine.pacing.skip_draws.store(0u, std::memory_order_relaxed);
		engine.correction.phase = 2;
		// The window's first row ran again with every word usable at the correction's boundary, but a peer row is final only
		// once it is confirmed: its own word, or a word its remote fighter read ahead, may still be predicted.
		if (row.completed)
		{
			const u32 window_start = engine.correction.at - engine.correction.depth;
			publish_through(match.peer.enabled                     ? std::min(window_start + 1, peer_first_unconfirmed(engine.correction.at)) :
							diagnostic_hooks::ledger_delay(engine) ? window_start + 1 :
																	 engine.correction.at);
		}
		if (match.peer.enabled || diagnostic_hooks::ledger_delay(engine))
			engine.correction.phase = 0; // Ready for the next learned mismatch.
		complete_takeover_bridge(row);
	}
}

void pbd::session_runtime::boundary::write_corrected_row(const update_sample& row)
{
	// Corrected re-execution of one window tick: recorded separately, never published.
	const std::chrono::nanoseconds::rep live_elapsed_ns = engine.live_stats ? std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - engine.correction.begin).count() : 0;
	if (engine.live_stats)
		engine.live_pub.replayed_tick(live_elapsed_ns);
	auto& text = engine.correction.row_text;
	text.clear();
	fmt::append(text,
		"{\"type\":\"corrected_update\",\"index\":%u,\"elapsed_ns\":%u,\"completed\":%s,\"failure\":%s,\"raw\":[%u,%u],\"before_counter\":%u,\"after_counter\":%u,",
		engine.reexecution.index, engine.live_stats ? live_elapsed_ns : std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - engine.correction.begin).count(),
		json_bool(row.completed), nullable_quoted(row.failure), row.raw[0], row.raw[1], row.before_counter, row.after_counter);
	diagnostic_hooks::append_syscall_times(engine, text);
	text += "\"ports\":[";
	for (u32 port = 0; port < 2; port++)
	{
		const auto& p = row.ports[port];
		fmt::append(text, "%s{\"port\":%u,\"injected\":%s,\"posted\":%s,\"injected_r3\":%u,\"raw\":%u,\"effective\":%u,\"held\":%u,\"rising\":%u,\"stored_held\":%u,\"stored_rising\":%u}",
			port ? "," : "", port, json_bool(p.injected), json_bool(p.posted), p.injected_r3, p.raw, p.effective, p.held, p.rising, p.stored_held, p.stored_rising);
	}
	text += "]}\n";
	engine.correction.file.write(pbd::correction_journal::kind::corrected_update, text.data(), text.size());
	if (row.completed)
		engine.pacing.replay_completed.fetch_add(1, std::memory_order_relaxed); // record only
}

void pbd::session_runtime::boundary::complete_takeover_bridge(const update_sample& row)
{
	if (playback.takeover.bridge.active)
	{
		const u32 completed = engine.reexecution.index;
		const u32 side = playback.takeover.bridge.side;
		engine.next_index = completed + 1;
		engine.correction.clock.replaying = false;
		engine.correction.active = playback.takeover.bridge.saved_correct;
		playback.takeover.bridge.active = false;
		if (practice.rewind && side == 3)
		{
			playback.takeover.phase = pbd::replay_takeover::phase::watching;
			playback.takeover.port = 0;
			playback.replay.control_port = 0;
			playback.replay.taken = false;
			playback.takeover.null_input = false;
			practice.complete_restore_bridge();
		}
		else if (side)
		{
			playback.takeover.phase = pbd::replay_takeover::phase::controlling;
			playback.takeover.port = side;
			playback.replay.control_port = side;
			playback.replay.taken = true;
			playback.takeover.start = completed;
			playback.takeover.start_frame = playback.takeover.keyframe.frame;
			playback.takeover.match = playback.takeover.keyframe.match;
			playback.takeover.deadline = completed + playback.takeover.frames;
		}
		else
		{
			playback.takeover.phase = pbd::replay_takeover::phase::watching;
			playback.takeover.port = 0;
			playback.replay.control_port = 0;
			playback.replay.taken = playback.takeover.bridge.taken;
			playback.takeover.null_input = false;
			playback.takeover.keyframe.valid = false;
			// Rewind checkpoints still compare the lifecycle count, so it keeps counting while they exist.
			g_pbd_takeover_anchor_live.store(!playback.rewind.points.empty(), std::memory_order_release);
		}
		const auto bridge_text = fmt::format("{\"type\":\"takeover_bridge\",\"to\":%u,\"from\":%u,\"completed\":%s,\"failure\":%s,\"next\":%u}\n",
			completed, playback.takeover.bridge.from, json_bool(row.completed), nullable_quoted(row.failure), engine.next_index);
		playback.replay.control_file.write(bridge_text.data(), bridge_text.size());
		if (!practice.rewind && row.completed && !row.failure)
		{
			const bool fighting = engine.session.in_match && engine.last_fight_index + 1 == engine.next_index;
			replay_steps steps{*this, engine.next_index, fighting};
			steps.log_event("take", static_cast<s32>(playback.replay.control_port));
			steps.publish();
		}
	}
}

void pbd::session_runtime::boundary::complete_live_row(u32 index, update_sample& row)
{
	if (practice.rewind && row.completed)
		practice.completed_input(index, engine.session.in_match, row.raw);
	engine.next_index = index + 1;
	// The rollback depth this PC reports to the other seat covers the current and the previous 120 boundaries.
	if (match.peer.seat_delay && ++match.peer.depth_window >= 120)
	{
		match.peer.depth_previous = std::exchange(match.peer.depth_current, 0u);
		match.peer.depth_window = 0;
	}
	if (engine.host_timing.enabled && row.completed)
		write_host_timing(engine, match, false);
	if (engine.live_stats)
	{
		engine.live_pub.boundary(engine.next_index);
		engine.live_pub.match(!engine.session.enabled || (engine.history_contains(index) && engine.match_at(index)));
		engine.live_pub.pace(index, std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count(),
			match.peer.enabled && row.completed && engine.checkpoint.tick && engine.tick_at(index).fight);
	}
	// Peer rows inside the window are published only from boundary confirmation; lockstep rows ran with received input.
	const bool provisional = match.peer.enabled                     ? index >= match.peer.window_begin && !diagnostic_hooks::past_peer_window(engine, match, index) :
	                         diagnostic_hooks::ledger_delay(engine) ? diagnostic_hooks::ledger_provisional(engine, index) :
	                                                                  engine.correction.active && engine.correction.phase == 0 && index + engine.correction.depth >= engine.correction.at && index < engine.correction.at;
	if (provisional)
	{
		// Predicted first-pass row: kept out of the update trace until corrected; its record goes to the correction file.
		auto& text = engine.correction.row_text;
		text.clear();
		fmt::append(text,
			"{\"type\":\"predicted_update\",\"index\":%u,\"completed\":%s,\"failure\":%s,\"raw\":[%u,%u],\"after_counter\":%u,"
			"\"held\":[%u,%u],\"rising\":[%u,%u]}\n",
			index, json_bool(row.completed), nullable_quoted(row.failure), row.raw[0], row.raw[1], row.after_counter,
			row.ports[0].held, row.ports[1].held, row.ports[0].rising, row.ports[1].rising);
		engine.correction.file.write(pbd::correction_journal::kind::predicted_update, text.data(), text.size());
	}
	else
	{
		publish_through(index + 1);
	}
	write_peer_end(index, row);
	if (!engine.history.practice_continuous && row.completed && index + 1 == engine.extent())
		finish(update_limit);
	// A controlled replay's input script runs past the recording for a taken side; untouched, it ends where the recording does.
	else if (row.completed && playback.replay.end_index && !playback.replay.taken && index + 1 >= playback.replay.end_index)
		finish(update_limit);
	// Graceful player stop: the records are written exactly as after a completed input script.
	else if (row.completed && !engine.stop_file.empty() && index % 16 == 0 && fs::is_file(engine.stop_file))
		finish(user_stopped);
	// An end asked for in game (the Start + Select hold) or by leaving VS mode ends the same way.
	else if (row.completed && engine.session.pending_end != collecting)
		finish(engine.session.pending_end);
}

void pbd::session_runtime::boundary::write_peer_end(u32 index, const update_sample& row)
{
	if (match.peer.enabled && row.completed && index + 1 == engine.extent())
	{
		// sync_stalls stays in the record at zero: time sync never stalls a peer.
		const auto text = fmt::format(
			"{\"type\":\"peer_end\",\"sent\":%u,\"received\":%u,\"duplicates\":%u,\"holds\":%u,\"hold_ns\":%u,\"corrections\":%u,\"confirmed\":%d,\"hash_checked\":%d,\"published\":%u,"
			"\"rtt_us\":{\"last\":%u,\"min\":%u,\"max\":%u,\"mean\":%u,\"count\":%u},\"endpoint_changes\":%u,\"dropped_foreign\":%u,\"input_delay\":%u,\"hash_deferred\":%u,"
			"\"wait_skipped\":%u,\"sync_stalls\":%u,\"sync_catchups\":%u,\"sync_slews\":%u,\"sync_requested_us\":%d,\"slewed_us\":%d,\"rx_overflow\":%u,\"wait_shallow_boundaries\":%u,\"samples_merged\":%u,"
			"\"seat_delay\":%s,\"opponent_input_delay\":%u,\"delay_steps\":%u,\"peer_delay_mismatch\":%u,\"peer_lead_short\":%u}\n",
			match.peer.link.sent, match.peer.link.received, match.peer.link.duplicates, match.peer.holds, match.peer.hold_ns, match.peer.corrections,
			match.peer.confirmed, match.peer.hash_checked, engine.published.load(),
			match.peer.rtt.last_us, match.peer.rtt.count ? match.peer.rtt.min_us : 0, match.peer.rtt.max_us, match.peer.rtt.count ? match.peer.rtt.sum_us / match.peer.rtt.count : 0, match.peer.rtt.count,
			match.peer.link.endpoint_changes, match.peer.link.dropped_foreign, match.peer.input_delay, match.peer.hash_deferred,
			match.peer.wait_skipped, 0u, match.peer.sync.catchups,
			match.peer.sync.slews, static_cast<s32>(match.peer.sync.requested_us), static_cast<s32>(engine.pacing.slewed_us.load()), match.peer.rx.overflow.load(),
			match.peer.sync.wait_shallow_boundaries, match.peer.live.entry_merged, match.peer.seat_delay ? "true" : "false", match.peer.opponent_delay,
			match.peer.delay_steps, match.peer.delay_mismatch, match.peer.lead_short);
		match.peer.file.write(text.data(), text.size());
		// The push model's totals (phase delay and fight-start prediction).
		const auto pushed_end = fmt::format("{\"type\":\"phase_delay_end\",\"fight_start\":%u,\"fight_mode\":%u,\"fills\":%u,\"redundant\":%u,\"deferred\":%u,\"forced\":%u,\"bootstrap_withheld\":%u,\"bootstrap_admitted\":%u,\"predrops\":%u,\"predrops_changed\":%u,\"suppressed_values\":%u,\"edges_deferred\":%u,\"beyond_tape\":%u,\"align_holds\":%u}\n",
			match.peer.fight_start, match.peer.fight_policy_number(), match.peer.live.fills, match.peer.live.redundant, match.peer.live.deferred, match.peer.live.forced,
			match.peer.live.bootstrap_withheld, match.peer.live.bootstrap_admitted, match.peer.live.predrops, match.peer.live.predrops_changed, match.peer.live.suppressed_values,
			match.peer.live.edges_deferred, match.peer.live.beyond_script, match.peer.sync.align_holds);
		match.peer.file.write(pushed_end.data(), pushed_end.size());
		// The other peer may still hold at this last lockstep boundary and nothing later carries it, so repeat the
		// final datagram for 50 ms.
		for (u32 k = 0; k < 10; k++)
		{
			peer_send(index);
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
}

void pbd::session_runtime::write_host_timing(rollback_engine& engine, const peer_match& match, bool end) noexcept
{
	auto& timing = engine.host_timing;
	if (!timing.enabled || timing.ended || !engine.correction.file)
		return;
	try
	{
		const auto counted = pbd::stall_metrics::host_counts().read();
		const pbd::host_timing::totals now{timing.replayed_ticks, match.peer.corrections, match.peer.hold_ns,
			engine.fault.events, engine.fault.capture_ns, engine.fault.arm_calls, engine.fault.arm_ns, timing.ring_ns, counted.scopes, counted.cpu_scopes,
			counted.points};
		const auto now_ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now().time_since_epoch()).count());
		if (end)
			timing.ended = true;
		if (end ? !timing.stretch.pending() : !timing.stretch.live(now_ns, now))
			return;
		const auto& host = pbd::host::current();
		auto& text = engine.correction.row_text;
		timing.stretch.row(text, engine.next_index, end, now_ns, now, {host.version, host.system, host.release, pbd::host::name(host.seen)});
		engine.correction.file.write(pbd::correction_journal::kind::host_timing, text.data(), text.size());
	}
	catch (...)
	{
		// Optional timing output must not throw into the game thread.
	}
}
