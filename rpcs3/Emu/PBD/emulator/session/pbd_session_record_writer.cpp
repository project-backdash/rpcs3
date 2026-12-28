#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_session_record_writer.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/session/pbd_freeze_records.h"
#include "Emu/PBD/emulator/session/pbd_upstream_counters.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_json_words.h"
#include "Emu/PBD/emulator/session/pbd_end_codes.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/display/pbd_shader_build.h"
#include "Emu/PBD/core/session/pbd_stall_metrics.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"
#include "Emu/RSX/RSXThread.h"

#include <chrono>
#include <string>
#include <thread>

using namespace pbd::session_runtime;

void record_writer::look_for_stop() noexcept
{
	const u64 now = data.now_ns();
	if (now < stop_next_ns)
		return;
	stop_next_ns = now + 50'000'000ull;
	data.shared.stop_file.look();
}

void record_writer::refresh_diagnostic()
{
	last_diagnostic = data.shared.diagnostic.read();
}

bool record_writer::disposable() const noexcept
{
	// Finite verification runs still require their complete output.
	return data.rows.practice_continuous || data.shared.trace;
}

void record_writer::run()
{
	// Routine health rows use published host facts; a triggered freeze record also reads saved fields and guest memory.
	if (data.settings.session_enabled)
	{
		const auto name = pbd::env::to_utf8(data.settings.directory / "session-health.jsonl");
		health.open(name, fs::rewrite);
		const auto snapshot_name = pbd::env::to_utf8(data.settings.directory / "session-health.snapshot");
		health_snapshot.open(snapshot_name, fs::rewrite);
		// Write the whole page before play, allocating its disk extent while capacity is available.
		observe_health();
	}

	for (;;)
	{
		look_for_stop();
		pbd::stall_metrics::drain(false);
		const u32 available = data.rows.published.load(std::memory_order_acquire);
		if (data.shared.trace)
		{
			data.shared.trace->consume([&](const pbd::session_runtime::trace_snapshot& captured)
				{
					try
					{
						return write_row(captured.index, nullptr, &captured);
					}
					catch (...)
					{
						return false;
					}
				});
			if (data.shared.trace->disabled() && !output_bad)
			{
				output_bad = true;
				pbd_session_log.error("Raw update/tick trace disabled after a write failure; the set continues.");
			}
			written = available;
			data.shared.written_through.store(written, std::memory_order_release);
		}
		else
			for (; !output_bad && written < available; written++)
			{
				if (!write_row(written, nullptr))
				{
					if (!disposable())
						fail_output();
					output_bad = true;
					pbd_session_log.error("Update trace output stopped; diagnostic output incomplete.");
					break;
				}
				data.shared.written_through.store(written + 1, std::memory_order_release);
			}
		if (output_bad && disposable())
		{
			written = available;
			data.shared.written_through.store(written, std::memory_order_release);
		}
		const u32 rewind_request = data.rewind.request.load(std::memory_order_acquire);
		if ((!output_bad || disposable()) && rewind_request != data.rewind.ack.load(std::memory_order_relaxed))
		{
			if (!rewind_rows(rewind_request))
				output_bad = true;
			continue;
		}
		const u32 reason = data.shared.reason.load();
		if (reason != collecting && !data.shared.callback.inside())
		{
			if (!output_bad && written != data.rows.published.load(std::memory_order_acquire))
				continue;
			announce_end(reason);
			const bool end_written = !output_bad && write_end(reason);
			const u32 final_reason = disposable() ? reason : output_bad || !end_written ? output_failed :
			                                                                              reason;
			if (final_reason == output_failed)
				data.shared.reason.store(output_failed);
			pbd::stall_metrics::drain(true);
			publish_end(final_reason);
			return;
		}
		observe_health();
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
}

bool record_writer::write_row(u32 index, const char* partial_reason, const pbd::session_runtime::trace_snapshot* captured)
{
	if (!captured && !data.rows.contains(index))
		return false;
	const auto& row = captured ? captured->row : data.rows.sample_at(index);
	const u32 injected = u32{row.ports[0].injected} + u32{row.ports[1].injected};
	const u32 posted = u32{row.ports[0].posted} + u32{row.ports[1].posted};
	if (data.settings.quiet)
	{
		completed += row.completed;
		injected_total += injected;
		return true;
	}
	const char* failure = row.failure ? row.failure : row.completed ? nullptr :
	                                                                  partial_reason;
	std::string ports = "[";
	for (u32 port = 0; port < 2; port++)
	{
		const auto& sample = row.ports[port];
		if (port)
			ports += ',';
		ports += pbd::json::object_writer{}
		             .integer("port", port)
		             .boolean("injected", sample.injected)
		             .boolean("posted", sample.posted)
		             .value("original_r3", number_or_null(sample.input_read_seen, sample.original_r3))
		             .value("injected_r3", number_or_null(sample.injected, sample.injected_r3))
		             .value("raw", number_or_null(sample.post_seen, sample.raw))
		             .value("effective", number_or_null(sample.post_seen, sample.effective))
		             .value("held", number_or_null(sample.post_seen, sample.held))
		             .value("rising", number_or_null(sample.post_seen, sample.rising))
		             .value("stored_held", number_or_null(sample.stored_held_read, sample.stored_held))
		             .value("stored_rising", number_or_null(sample.stored_rising_read, sample.stored_rising))
		             .text();
	}
	ports += ']';
	const auto line = pbd::json::object_writer{}
	                      .string("type", "update")
	                      .integer("index", index)
	                      .boolean("entry_seen", row.entry_seen)
	                      .integer("stage", row.stage)
	                      .integer("last_pc", row.last_pc)
	                      .integer("host_start_ns", row.host_start_ns)
	                      .integer("host_end_ns", row.host_end_ns)
	                      .integer("hook_duration_ns", row.hook_duration_ns)
	                      .value("before_counter", number_or_null(row.before_read, row.before_counter))
	                      .value("after_counter", number_or_null(row.after_read, row.after_counter))
	                      .value("entry_r1", number_or_null(row.entry_seen, row.entry_r1))
	                      .integer_array("raw", row.raw)
	                      .integer("injected_ports", injected)
	                      .integer("posted_ports", posted)
	                      .boolean("completed", row.completed)
	                      .value("failure", nullable_quoted(failure))
	                      .value("soft", nullable_quoted(row.soft))
	                      .value("ports", ports)
	                      .line();
	if (data.files.updates.write(line.data(), line.size()) != line.size())
		return false;
	const bool battle = data.settings.session_enabled && (captured ? captured->in_match : data.rows.match_at(index) != 0);
	if (!write_tick_row(index, row, partial_reason, battle, captured ? &captured->tick : nullptr))
		return false;
	completed += row.completed;
	injected_total += injected;
	return true;
}

bool record_writer::write_tick_row(u32 index, const update_sample& row, const char* partial_reason, bool battle, const tick_sample* captured)
{
	if (data.settings.tick && row.entry_seen)
	{
		const auto& tick = captured ? *captured : data.rows.tick_at(index);
		const u32 mask = data.settings.session_enabled && !battle ? data.settings.menu_hash_mask : 7u;
		const char* failure = row.failure ? row.failure : row.completed ? nullptr :
		                                                                  partial_reason;
		// In parts: GCC needs hours for one chain of this length when it checks every call's object.
		pbd::json::object_writer line;
		line.string("type", "tick")
			.integer("index", index)
			.integer("consumer", row.before_counter)
			.integer("session_segment", tick.session_segment)
			.integer("sync_hash_mask", mask)
			.integer("gate_hold", tick.gate_hold)
			.boolean("witness_read", tick.counted)
			.integer_array("witness", tick.battle_counters)
			.boolean("checked", tick.checked)
			.value("one_tick", tick.checked ? json_bool(tick.one_tick) : "null");
		line.boolean("ring_captured", tick.ring_captured)
			.integer("ring_capture_ns", tick.ring_capture_ns)
			.integer("ring_pages_ns", tick.ring_pages_ns)
			.integer("ring_context_ns", tick.ring_context_ns)
			.integer("ring_calls", tick.ring_calls)
			.integer("faults", tick.faults)
			.integer("fault_ns", tick.fault_ns);
		line.boolean("combat_read", tick.combat_read)
			.hex_array("combat", tick.combat)
			.hex("audio_bookkeeping", tick.audio_bookkeeping)
			.boolean("hash_relaxed", tick.hash_relaxed)
			.integer("ring_bytes", tick.ring_bytes)
			.integer("rollback_depth", tick.rollback_depth)
			.integer("rtt_us", tick.rtt_us);
		line.boolean("generator_read", tick.generator_read)
			.integer("generator_base", tick.generator_base)
			.hex("generator_seed", tick.generator_seed)
			.hex("generator_digest", tick.generator_digest);
		line.boolean("countdown_read", tick.countdown_read)
			.integer("countdown", tick.countdown)
			.integer("battle_time", tick.battle_time)
			.integer("battle_reads", tick.battle_reads)
			.integer("battle_clock_version", tick.battle_clock_version)
			.integer("battle_frame_samples", tick.battle_frame_samples);
		line.boolean("monitor_read", tick.monitor_read)
			.integer("monitor_state", tick.monitor_state)
			.integer("monitor_start", tick.monitor_start)
			.integer("monitor_end", tick.monitor_end)
			.integer("monitor_index", tick.monitor_index)
			.integer("frame_start", tick.frame_start)
			.boolean("frame_start_adapted", tick.frame_start_adapted);
		line.boolean("effect_read", tick.effect_read)
			.hex_array("effect", tick.effect)
			.hex_array("effect_pages", tick.effect_pages)
			.boolean("round_reset", tick.round_reset)
			.integer_array("scene", tick.scene)
			.integer("frame_counter", tick.frame_counter);
		line.boolean("fight", tick.fight)
			.integer("fight_count", tick.fight_count)
			.boolean("lockstep", tick.lockstep)
			.boolean("update_completed", row.completed)
			.value("failure", nullable_quoted(failure));
		const auto tick_line = line.line();
		if (data.files.ticks.write(tick_line.data(), tick_line.size()) != tick_line.size())
			return false;
	}
	return true;
}

bool record_writer::rewind_rows(u32 rewind_request)
{
	const u32 to = data.rewind.to, from = data.rewind.from;
	if (data.rows.practice_continuous)
	{
		completed = data.rows.practice_rewind_prefix.completed;
		injected_total = data.rows.practice_rewind_prefix.injected;
	}
	else
	{
		const u32 limit = data.rows.extent();
		for (u32 t = to; t < from && t < limit; t++)
		{
			const auto& old = data.rows.sample_at(t);
			completed -= old.completed;
			injected_total -= u32{old.ports[0].injected} + u32{old.ports[1].injected};
		}
	}
	const auto marker = pbd::json::object_writer{}
	                        .string("type", "takeover_restore")
	                        .integer("pass", data.rewind.pass)
	                        .integer("to", to)
	                        .integer("from", from)
	                        .string("action", data.rewind.action.data())
	                        .integer("restore_ns", data.rewind.ns)
	                        .integer("pages", data.rewind.pages)
	                        .line();
	if (!data.settings.quiet && !output_bad &&
		(data.files.updates.write(marker.data(), marker.size()) != marker.size() ||
			(data.settings.tick && data.files.ticks.write(marker.data(), marker.size()) != marker.size())))
	{
		output_bad = true;
		if (!disposable())
		{
			fail_output();
			return false;
		}
	}
	written = to;
	data.shared.written_through.store(to, std::memory_order_release);
	data.rewind.ack.store(rewind_request, std::memory_order_release);
	return true;
}

bool record_writer::write_end(u32 reason)
{
	if (reason == output_failed)
		return false;
	// Stop can arrive between port probes. After the gate drains, the
	// inactive producer cannot touch its unfinished row; emit it explicitly.
	if (!data.shared.trace && data.ending.update_active && (data.rows.practice_continuous || written < data.rows.extent()))
	{
		if (!write_row(written, reason_text(reason)))
		{
			pbd_session_log.error("Partial-port update trace write failed; output incomplete.");
			return false;
		}
		written++;
	}
	const u32 requested = data.settings.end_index && !data.ending.taken ? data.settings.end_index : data.rows.extent();
	const bool complete = reason == update_limit && completed == requested && (!data.shared.trace || !data.shared.trace->dropped());
	const auto end = pbd::json::object_writer{}
	                     .string("type", "end")
	                     .integer("observed_updates", written)
	                     .integer("completed_updates", completed)
	                     .integer("injected_ports", injected_total)
	                     .string("status", complete ? "complete" : "incomplete")
	                     .string("reason", reason_text(reason))
	                     .line();
	bool success = true;
	if (!data.settings.quiet && data.files.updates.write(end.data(), end.size()) != end.size())
	{
		pbd_session_log.error("Update trace end write failed; output incomplete.");
		success = false;
	}
	if (data.settings.tick && !data.settings.quiet)
	{
		const auto tick_end = pbd::json::object_writer{}
		                          .string("type", "end")
		                          .integer("rows", written)
		                          .string("status", complete ? "complete" : "incomplete")
		                          .string("reason", reason_text(reason))
		                          .integer("flip_absorbed", g_pbd_flip_double_done.load())
		                          .integer("flip_redelivered", g_pbd_flip_redelivered.load())
		                          .integer("flip_dropped", g_pbd_flip_dropped.load())
		                          .integer("flip_resets", g_pbd_flip_resets.load())
		                          .line();
		if (data.files.ticks.write(tick_end.data(), tick_end.size()) != tick_end.size())
		{
			pbd_session_log.error("Tick trace end write failed; output incomplete.");
			success = false;
		}
	}
	if (!complete)
		pbd_session_log.error("Update latch ended incomplete (%s); %u updates completed, %u ports injected.", reason_text(reason), completed, injected_total);
	return success;
}

void record_writer::observe_health()
{
	if (const u64 now = data.now_ns(); now >= diagnostic_next_ns)
	{
		diagnostic_next_ns = now + 1'000'000'000ull;
		refresh_diagnostic();
	}
	// Read before the callback's time, so a hold's entry cannot count as an idle boundary.
	const bool idle = !data.shared.callback.inside();
	const u64 menu_poll = data.shared.callback.menu_poll_ns();
	freeze_quiet.observe(Emu.IsPaused(), pbd::held_presentation::output().parked(),
		!idle && pbd::game_overlay::hold_live(data.now_ns(), menu_poll), data.now_ns());
	const bool battle = data.published_battle();
	if (battle)
		pbd::shader_build::renderer().mark_fight();
	const auto traffic = data.shared.network.try_traffic();
	health_network_lock_busy = !traffic;
	const auto network_sequence = traffic ? traffic->sequence : health_network_sequence;
	if (const u64 now = data.now_ns(); traffic && (health || health_snapshot) && (now >= health_next_ns || network_sequence != health_network_sequence))
	{
		const auto captured = data.shared.network.try_get();
		health_network_lock_busy = !captured;
		if (captured)
		{
			const auto& network = *captured;
			health_network_sequence = network.sequence;
			health_next_ns = now + 1'000'000'000ull;
			const u64 last = freeze_quiet.since(data.shared.callback.last_ns());
			const auto at_us = session_us();
			const auto state =
				health_activity.observe(data.rows.published.load(std::memory_order_acquire), now, battle, freeze_quiet.held(), network.recovering);
			const auto line = pbd::session_health::health_row(++health_sequence, state, last && now > last ? (now - last) / 1000000 : 0,
				network.enabled ? std::optional(pbd::peer_recovery::status_json(network, at_us)) : std::nullopt, network.progress);
			if (health && health.write(line.data(), line.size()) != line.size())
				health.close();
			if (health_snapshot)
			{
				// A page that could not be written is written again with the next pulse: the launcher calls a game without
				// pulses frozen.
				if (const auto page = pbd::session_health::snapshot(line); page && health_snapshot.seek(0) == 0)
					health_snapshot.write(page->data(), page->size());
			}
		}
	}
	if (const u64 last = data.shared.callback.last_ns(); idle && last)
	{
		const u64 now_ns = data.now_ns();
		const u64 quiet_from = freeze_quiet.since(last);
		if (freeze_stalls.take(freeze_quiet.held(), quiet_from, now_ns))
			dump_freeze(now_ns, last);
		// The stall watch acts where the probe only records: 10 s without a boundary in battle
		// while the other PC is still heard ends the game as frozen.
		const auto now_us = session_us();
		const auto build = pbd::shader_build::renderer().read();
		const u64 built_ns = session_ns(build.ended_ns);
		if (!stall_stopped && pbd::session_health::stalled({.idle = true,
								  .battle = battle,
								  .held = freeze_quiet.held(),
								  .boundary_seen = true,
								  .quiet_from_ns = quiet_from,
								  .now_ns = now_ns,
								  .peer_heard_us = data.shared.peer_heard_us.load(std::memory_order_acquire),
								  .now_us = now_us,
								  .renderer_building = build.current != pbd::shader_build::kind::none,
								  .renderer_built_ns = built_ns}))
			stall_stopped = stall_stop((now_ns - quiet_from) / 1'000'000);
	}
}

u64 record_writer::session_ns(u64 steady_ns) const
{
	const auto origin = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(data.settings.origin.time_since_epoch()).count());
	return steady_ns > origin ? steady_ns - origin : 0;
}

void record_writer::dump_freeze(u64 now_ns, u64 last)
{
	std::string text =
		fmt::format("PBD freeze probe: no tick boundary for %u ms\nfreeze_schema 4 capture read_from_outside consistency best_effort_saved_fields\n",
			(now_ns - last) / 1000000);
	text += fmt::format("foreign_first_writes %u source current_game_fault_counter\n", data.shared.foreign_writes.total());
	if (health_network_lock_busy)
		text += "network health unavailable: lock busy\n";
	// Slot ownership transfers only complete records, even if the owner stops midway through its next publication.
	refresh_diagnostic();
	const auto& snapshot = last_diagnostic;
	text += fmt::format("Last published boundary: generation %u sequence %u next_index %u repeat_active %u correct_at %u depth %u\n",
		snapshot.generation, snapshot.sequence, snapshot.next_index, u32{snapshot.reexecution_active}, snapshot.correction_at, snapshot.correction_depth);
	if (const auto render = rsx::get_current_renderer())
	{
		text += render->pbd_freeze_state();
		text += fmt::format("progress_evidence no_session_boundary_since_ns %u observed_ns %u clock session_relative driver_call unavailable\n", last, now_ns);
		text += fmt::format("RSX %s\npacing: marker_write %u markers_missed %u frames_ended %u credits %u granted %u posted %u skip_draws %u exact %u\n",
			render->pbd_debug_state(), data.shared.pacing.marker_write.load(), data.shared.pacing.markers_missed.load(),
			static_cast<u32>(data.shared.pacing.frames_ended.load()), static_cast<u32>(data.shared.pacing.credits.load()),
			static_cast<u32>(data.shared.pacing.granted.load()), static_cast<u32>(data.shared.pacing.posted.load()),
			static_cast<u32>(data.shared.pacing.skip_draws.load()), static_cast<u32>(data.shared.pacing.exact.load()));
	}
	text += pbd::shader_build::describe(pbd::shader_build::renderer().read(), pbd::steady_ns()) + "\n";
	text += fmt::format("load_progress source last_boundary segment %u segment_index %u matches %u in_match %u gate_segment %u ready_index_plus_one %u "
						"tested_through %u gate_open %u boundary_age_ms %u\n",
		snapshot.segment, snapshot.segment_index, snapshot.matches, u32{snapshot.in_match}, snapshot.gate_segment, snapshot.ready, snapshot.through,
		u32{snapshot.gate_open}, (now_ns - last) / 1000000);
	text += pbd::freeze_probe::scene_records();
	text += pbd::freeze_probe::thread_records();
	text += pbd::freeze_probe::geometry_probe();
	const bool saved = pbd::diagnostics::write_freeze(freeze_file, data.settings.directory, text);
	pbd_session_log.error("Freeze probe: no tick boundary for 4 s; freeze-probe.txt status %s bytes %u.", saved ? "written" : "write_failed", text.size());
	// A missing boundary establishes no cause. Keep this diagnostic observational; peer/session liveness owns failure policy.
}
