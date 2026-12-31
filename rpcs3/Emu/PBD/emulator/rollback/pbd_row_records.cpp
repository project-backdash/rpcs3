#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_row_records.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_json_words.h"

void pbd::session_runtime::write_corrected_row(const pbd::configuration::environment& switches, correction_state& correction,
	pbd::replay_pacing::channel& pacing, u32 index, const update_sample& row)
{
	// A re-executed window tick: recorded separately, and only in a measured game. It is never published.
	if (switches.launch().measured)
		correction.file.write_line(pbd::correction_journal::kind::corrected_update, [&]
			{
				const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - correction.begin).count();
				auto& text = correction.row_text;
				text.clear();
				fmt::append(text,
					"{\"type\":\"corrected_update\",\"index\":%u,\"elapsed_ns\":%u,\"completed\":%s,"
					"\"failure\":%s,\"raw\":[%u,%u],\"before_counter\":%s,\"after_counter\":%s,\"input_counter_gap\":%s,\"ports\":[",
					index, elapsed, json_bool(row.completed), nullable_quoted(row.failure),
					row.raw[0], row.raw[1], number_or_null(row.before_read, row.before_counter), number_or_null(row.after_counter), json_bool(row.counter_gap));
				for (u32 port = 0; port < 2; port++)
				{
					const auto& p = row.ports[port];
					const auto words = p.latched.value_or(latched_words{});
					fmt::append(text,
						"%s{\"port\":%u,\"injected\":%s,\"posted\":%s,\"injected_r3\":%u,\"raw\":%u,"
						"\"effective\":%u,\"held\":%u,\"rising\":%u,\"stored_held\":%u,\"stored_rising\":%u}",
						port ? "," : "", port, json_bool(p.injected_r3.has_value()), json_bool(p.posted), p.injected_r3.value_or(0),
						words.raw, words.effective, words.held, words.rising, p.stored_held.value_or(0), p.stored_rising.value_or(0));
				}
				text += "]}\n";
				return std::string_view(text);
			});
	if (row.completed)
		pacing.replay_completed.fetch_add(1, std::memory_order_relaxed); // record only
}

void pbd::session_runtime::write_predicted_row(const pbd::configuration::environment& switches, correction_state& correction, u32 index,
	const update_sample& row)
{
	if (!switches.launch().measured)
		return;
	correction.file.write_line(pbd::correction_journal::kind::predicted_update, [&]
		{
			auto& text = correction.row_text;
			text.clear();
			const std::array held{row.ports[0].latched.value_or(latched_words{}), row.ports[1].latched.value_or(latched_words{})};
			fmt::append(text,
				"{\"type\":\"predicted_update\",\"index\":%u,\"completed\":%s,\"failure\":%s,\"raw\":[%u,%u],\"after_counter\":%s,\"input_counter_gap\":%s,"
				"\"held\":[%u,%u],\"rising\":[%u,%u]}\n",
				index, json_bool(row.completed), nullable_quoted(row.failure), row.raw[0], row.raw[1], number_or_null(row.after_counter), json_bool(row.counter_gap),
				held[0].held, held[1].held, held[0].rising, held[1].rising);
			return std::string_view(text);
		});
}

void pbd::session_runtime::write_peer_end(const tick_rows& rows, const pbd::replay_pacing::channel& pacing, peer_state& peer)
{
	peer.file.write_line([&]
		{
			// Read before the rows are built. The vblank and receive threads keep advancing slewed_us and rx_overflow.
		    // Time sync never stalls a peer, so sync_stalls stays at zero.
			const u32 published = rows.published.load();
			const s32 slewed_us = static_cast<s32>(pacing.slewed_us.load());
			const u32 rx_overflow = peer.rx.overflow.load();
			const auto& rtt = peer.rtt;
			const auto rtt_us = pbd::json::object_writer{}
		                            .integer("last", rtt.last_us)
		                            .integer("min", rtt.count ? rtt.min_us : 0)
		                            .integer("max", rtt.max_us)
		                            .integer("mean", rtt.count ? rtt.sum_us / rtt.count : 0)
		                            .integer("count", rtt.count)
		                            .text();
			return pbd::json::object_writer{}
		        .string("type", "peer_end")
		        .integer("sent", peer.link.sent)
		        .integer("received", peer.link.received)
		        .integer("duplicates", peer.link.duplicates)
		        .integer("holds", peer.prediction.holds)
		        .integer("hold_ns", peer.prediction.hold_ns)
		        .integer("corrections", peer.prediction.corrections)
		        .integer("confirmed", peer.confirmation.confirmed)
		        .integer("hash_checked", peer.confirmation.hash_checked)
		        .integer("published", published)
		        .value("rtt_us", rtt_us)
		        .integer("endpoint_changes", peer.link.endpoint_changes)
		        .integer("dropped_foreign", peer.link.dropped_foreign)
		        .integer("input_delay", peer.delay.input_delay)
		        .integer("hash_deferred", peer.confirmation.hash_deferred)
		        .integer("states_compared", peer.confirmation.session_states.compared + peer.confirmation.segment_states.compared)
		        .integer("states_missing", peer.confirmation.session_states.missing + peer.confirmation.segment_states.missing)
		        .integer("wait_skipped", peer.prediction.wait_skipped)
		        .integer("sync_stalls", 0)
		        .integer("sync_catchups", peer.sync.catchups)
		        .integer("sync_slews", peer.sync.slews)
		        .integer("sync_requested_us", static_cast<s32>(peer.sync.requested_us))
		        .integer("slewed_us", slewed_us)
		        .integer("rx_overflow", rx_overflow)
		        .integer("wait_shallow_boundaries", peer.sync.wait_shallow_boundaries)
		        .integer("samples_merged", peer.live.entry_merged)
		        .boolean("seat_delay", peer.delay.opponent_delay.has_value())
		        .integer("opponent_input_delay", peer.delay.opponent_delay.value_or(0))
		        .integer("delay_steps", peer.delay.steps)
		        .integer("peer_delay_mismatch", peer.delay.mismatch)
		        .integer("peer_lead_short", peer.delay.lead_short)
		        .line();
		});
	// The push model's totals (phase delay and fight-start prediction).
	peer.file.write_line([&]
		{
			return pbd::json::object_writer{}
		        .string("type", "phase_delay_end")
		        .integer("fight_start", peer.phase.fight_start)
		        .integer("fight_mode", peer.fight_policy_number())
		        .integer("fills", peer.live.fills)
		        .integer("redundant", peer.live.redundant)
		        .integer("deferred", peer.live.deferred)
		        .integer("forced", peer.live.forced)
		        .integer("bootstrap_withheld", peer.live.bootstrap_withheld)
		        .integer("bootstrap_admitted", peer.live.bootstrap_admitted)
		        .integer("predrops", peer.live.predrops)
		        .integer("predrops_changed", peer.live.predrops_changed)
		        .integer("suppressed_values", peer.live.suppressed_values)
		        .integer("edges_deferred", peer.live.edges_deferred)
		        .integer("beyond_tape", peer.live.beyond_script)
		        .integer("align_holds", peer.sync.align_holds)
		        .line();
		});
}

void pbd::session_runtime::write_host_timing(pbd::host_timing::state& timing, correction_state& correction, write_capture& writes,
	u32 next_index, const peer_state::prediction_state& prediction, bool end) noexcept
{
	if (!timing.enabled || timing.ended || !correction.file)
		return;
	try
	{
		const auto counted = pbd::stall_metrics::host_counts().read();
		const auto fault = writes.counts();
		const pbd::host_timing::totals now{timing.replayed_ticks, prediction.corrections, prediction.hold_ns,
			fault.events, fault.capture_ns, fault.arm_calls, fault.arm_ns, timing.ring_ns,
			counted.scopes, counted.cpu_scopes, counted.points};
		const u64 now_ns = pbd::steady_ns();
		if (end)
			timing.ended = true;
		if (end ? !timing.stretch.pending() : !timing.stretch.live(now_ns, now))
			return;
		const auto& host = pbd::host::current();
		auto& text = correction.row_text;
		timing.stretch.row(text, next_index, end, now_ns, now, {host.version, host.system, host.release, pbd::host::name(host.seen)});
		correction.file.write(pbd::correction_journal::kind::host_timing, text.data(), text.size());
	}
	catch (...)
	{
		// Optional timing output must not throw into the game thread. It runs at every boundary, so only the first
		// failure is logged.
		if (!std::exchange(timing.failure_logged, true))
			pbd_session_log.warning("Host timing row not written: %s", pbd::current_exception_text());
	}
}
