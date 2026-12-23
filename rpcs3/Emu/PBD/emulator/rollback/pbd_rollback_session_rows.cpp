// The rows the session writes: the match replay's events and segments, the publication of confirmed rows, the mismatch
// evidence, and the trace header and the writer thread.
#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_memory_dump_native.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include <functional>
#include "rpcs3_version.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

void pbd::session_runtime::finish_match_summary(rollback_engine& engine, const peer_match& match, bool completed)
{
	if (!engine.match_summary.active)
		return;
	pbd::foreign_writes::snapshot foreign;
	{
		fault_guard guard(engine.fault.lock);
		foreign = engine.foreign_writes.finish();
	}
	const auto build = rpcs3::get_verbose_version();
	const auto text = pbd::match_summary::row(engine.match_summary,
		{match.peer.input_delay, match.peer.delay_auto && match.peer.delay_forced < 0, match.peer.allow_auto_zero,
			match.peer.rtt.ring, match.peer.rtt.ring_count, build, foreign,
			match.peer.seat_delay ? std::optional<u32>{match.peer.opponent_delay} : std::nullopt, match.peer.delay_mismatch,
			match.peer.lead_short, match.peer.live.forced, match.peer.live.predrops},
		completed);
	engine.match_summary.active = false;
	if (engine.session.enabled && !engine.status_directory.empty() && !engine.match_summary_file.append(engine.status_directory / "match-summaries.jsonl", text))
		pbd_session_log.error("Match summary row could not be appended.");
}

void pbd::session_runtime::boundary::replay_refuse(u32 boundary, const char* reason)
{
	if (!playback.match_replay.requested || playback.match_replay.refused)
		return;
	playback.match_replay.refused = true;
	pbd_session_log.warning("Match replay withheld at boundary %u: %s", boundary, reason);
	if (match.peer.file)
	{
		const auto text = fmt::format("{\"type\":\"replay_refused\",\"match\":1,\"boundary\":%u,\"reason\":\"%s\"}\n", boundary, reason);
		match.peer.file.write(text.data(), text.size());
	}
}

void pbd::session_runtime::boundary::replay_events(const pbd::match_recording::events& rows)
{
	using namespace pbd::match_recording;
	if (rows.refused != refusal::none)
	{
		const auto reason = fmt::format("native_lifecycle_%u", static_cast<u32>(rows.refused));
		replay_refuse(engine.next_index, reason.c_str());
		return;
	}
	for (u32 i = 0; i < rows.count; ++i)
	{
		const auto& row = rows.values[i];
		std::string text;
		switch (row.type)
		{
		case kind::clean_start:
			text = fmt::format("{\"type\":\"replay_clean_start\",\"match\":%u,\"boundary\":%u,\"counter\":%u,\"clean_loaded\":true,\"seed\":%u,\"recipe_sha256\":\"%s\",\"title_id\":\"NPUB30009\",\"stage_sync\":%s}\n",
				row.match, row.boundary, row.counter, engine.session.seed, playback.match_replay.recipe_sha256, json_bool(playback.match_replay.stage_sync));
			break;
		case kind::vs:
		case kind::intro:
			text = fmt::format("{\"type\":\"replay_presentation\",\"match\":%u,\"boundary\":%u,\"phase\":\"%s\"}\n",
				row.match, row.boundary, row.type == kind::vs ? "vs" : "intro");
			break;
		case kind::round_start:
		case kind::round_fight:
		case kind::round_end:
			text = fmt::format("{\"type\":\"replay_round_%s\",\"match\":%u,\"round\":%u,\"boundary\":%u}\n",
				row.type == kind::round_start ? "start" : row.type == kind::round_fight ? "fight" :
																						  "end",
				row.match, row.round, row.boundary);
			break;
		case kind::match_end:
			text = fmt::format("{\"type\":\"replay_match_end\",\"match\":%u,\"boundary\":%u,\"score_left\":%u,\"score_right\":%u,\"winner\":%s,\"end_reason\":\"completed\"}\n",
				row.match, row.boundary, row.score_left, row.score_right,
				row.outcome == winner::left ? "\"left\"" : row.outcome == winner::right ? "\"right\"" :
																						  "null");
			break;
		}
		if (!text.empty() && (!match.peer.file || match.peer.file.write(text.data(), text.size()) != text.size()))
		{
			replay_refuse(row.boundary, "marker_write_failed");
			return;
		}
	}
}

void pbd::session_runtime::boundary::replay_segment(u32 boundary)
{
	if (!playback.match_replay.requested || playback.match_replay.refused || !playback.match_replay.lifecycle.active())
		return;
	// The exit barrier is the exclusive match end, so it cannot open an empty segment of this replay.
	if (engine.session.in_match)
		return;
	u32 counter = 0;
	if (!read_word(pbd::supported_game::frame_counter, counter) || playback.match_replay.segment >= 255)
	{
		replay_refuse(boundary, "segment_metadata_invalid");
		return;
	}
	const auto text = fmt::format("{\"type\":\"replay_segment\",\"match\":1,\"segment\":%u,\"boundary\":%u,\"counter\":%u}\n",
		++playback.match_replay.segment, boundary, counter);
	if (!match.peer.file || match.peer.file.write(text.data(), text.size()) != text.size())
		replay_refuse(boundary, "marker_write_failed");
}

void pbd::session_runtime::boundary::replay_publish(u32 through)
{
	if (!playback.match_replay.requested || playback.match_replay.refused || !playback.match_replay.lifecycle.active())
		return;
	const u32 stop = playback.match_replay.end_pending ? std::min(through, playback.match_replay.end.boundary) : through;
	for (; playback.match_replay.next < stop && playback.match_replay.next < engine.history.match_replay_observed.size(); ++playback.match_replay.next)
	{
		const u32 next = playback.match_replay.next;
		if (engine.history.match_replay_observed[next])
			replay_events(playback.match_replay.lifecycle.observe(engine.history.match_replay_observations[next]));
		else if (engine.sample_at(next).entry_seen)
			replay_refuse(next, "confirmed_phase_missing");
		// Alignment gaps never executed an input update; only observed boundaries can carry a native phase.
		if (playback.match_replay.refused)
			return;
	}
	if (playback.match_replay.end_pending && through >= playback.match_replay.end.boundary)
	{
		replay_events(playback.match_replay.lifecycle.observe(playback.match_replay.end));
		playback.match_replay.end_pending = false;
	}
}

void pbd::session_runtime::boundary::publish_lobby_through(u32 through)
{
	if (match.lobby.set && !match.lobby.set->publish_through(through, [&](u32 boundary)
							   {
								   return boundary < engine.history.samples.size() && engine.sample_at(boundary).entry_seen;
							   },
							   [&](u32 boundary)
							   {
								   const auto& row = engine.sample_at(boundary);
								   return pbd::lobby_set::input_records{row.raw,
									   {static_cast<u16>(row.ports[0].injected_r3), static_cast<u16>(row.ports[1].injected_r3)},
									   row.completed && !row.failure && row.ports[0].injected && row.ports[0].posted && row.ports[1].injected && row.ports[1].posted, engine.tick_at(boundary).look_slots};
							   },
							   [&](u32 boundary)
							   {
								   const auto& tick = engine.tick_at(boundary);
								   return pbd::lobby_set::sync_facts{boundary, tick.session_segment, tick.frame_counter, tick.scene[0],
									   engine.history.match_ticks[boundary] ? 7u : engine.session.menu_hash_mask, tick.gate_hold, tick.combat,
									   tick.read && tick.combat_read && tick.generator_read};
							   }))
	{
		// Publication can reject an older confirmed sample after the current tick has completed.
		// Report that immutable sample rather than the speculative guest state at this callback.
		if (const auto rejected = match.lobby.set->last_refusal())
			pbd_session_log.warning("Lobby confirmed lifecycle refused at boundary %u: reason=%u, phase=%u, pending=%u, phase_verified=%u, result_verified=%u, score=%u/%u, outcome=%u",
				rejected->phase.boundary, static_cast<u32>(rejected->reason), static_cast<u32>(rejected->phase.native_phase), rejected->picks.pending_phase,
				rejected->phase.phase_verified, rejected->phase.result_verified, rejected->phase.score_left, rejected->phase.score_right,
				static_cast<u32>(rejected->phase.outcome));
		finish(guard_failed);
	}
	if (match.lobby.set && match.lobby.channel)
	{
		const auto& identity = match.lobby.channel->identity();
		// Scores come only from the confirmed lifecycle, under the same context lock as the health identity.
		match.peer.link.recovery.observe_progress(identity.session_id, identity.set_id, match.peer.session, match.peer.link.auth.epoch(),
			match.lobby.set->confirmed_progress());
	}
}

void pbd::session_runtime::boundary::publish_through(u32 through)
{
	pbd::stall_metrics::scope measure_publish("confirmed_publication", through, 0, true, 200'000);
	const u32 before = engine.published.load(std::memory_order_acquire);
	if (through <= before)
	{
		// The natural end can be observed after its input watermark was published by a scene barrier.
		// Consume that terminal observation even when no new confirmed input advances.
		publish_lobby_through(through);
		return;
	}
	if (engine.history.practice_continuous)
		for (u32 index = before; index < through; ++index)
		{
			if (!engine.history_contains(index))
			{
				finish(output_failed);
				return;
			}
			const auto& row = engine.sample_at(index);
			engine.history.practice_produced.completed += row.completed;
			engine.history.practice_produced.injected += u32{row.ports[0].injected} + u32{row.ports[1].injected};
		}
	// Marker observations from a predicted update are replaced by its corrected pass before this confirmed prefix advances.
	replay_publish(through);
	if (playback.match_replay.live.enabled() || engine.session.start_skip)
		for (u32 boundary = before; boundary < through; ++boundary)
		{
			if (!engine.history_contains(boundary) && playback.match_replay.live.enabled())
			{
				playback.match_replay.live.abandon_game("confirmed_history_unavailable");
			}
			if (!engine.history_contains(boundary))
				continue;
			const auto& row = engine.sample_at(boundary);
			const auto& tick = engine.tick_at(boundary);
			if (playback.match_replay.live.enabled() && row.entry_seen &&
				(!row.completed || row.failure || !row.ports[0].injected || !row.ports[1].injected))
			{
				playback.match_replay.live.abandon_game("confirmed_input_unavailable");
			}
			const bool executed = row.entry_seen && row.completed && !row.failure && row.ports[0].injected && row.ports[1].injected;
			if (playback.match_replay.live.enabled() && !playback.match_replay.live.confirmed(boundary, tick.session_segment, row.before_counter,
															{static_cast<u16>(row.ports[0].injected_r3), static_cast<u16>(row.ports[1].injected_r3)}, tick.scene[0], executed,
															{boundary, tick.session_segment, tick.frame_counter, tick.scene[0], engine.match_at(boundary) ? 7u : engine.session.menu_hash_mask,
																tick.gate_hold, tick.combat, tick.read && tick.combat_read && tick.generator_read}))
			{
				playback.match_replay.live.abandon_game("confirmed_prefix_refused");
			}
			if (executed && engine.session.enabled && engine.session.start_skip && engine.match_at(boundary))
				for (u32 port = 0; port < 2; ++port)
				{
					// Only a held Start makes a decision; every other confirmed boundary leaves here.
					if (!(row.raw[port] & pbd::session_start::start_button))
						continue;
					const auto text = pbd::session_start::describe({boundary, port, row.raw[port], row.ports[port].injected_r3,
						row.start_phase, row.before_counter, row.after_counter, tick.round_reset});
					if (text.empty())
						continue;
					const bool masked = !(row.ports[port].injected_r3 & 0x0800);
					(masked ? engine.session.start_fight_masked : engine.session.start_passed)++;
					if (match.peer.file)
						match.peer.file.write(text.data(), text.size());
				}
		}
	publish_lobby_through(through);
	if (through > engine.published.load(std::memory_order_acquire))
	{
		if (engine.trace)
			for (u32 index = engine.published.load(std::memory_order_relaxed); index < through; ++index)
				engine.trace->push({index, engine.sample_at(index), engine.tick_at(index), engine.match_at(index) != 0});
		engine.published.store(through, std::memory_order_release);
		if (pbd::move_observer::armed())
			pbd::move_observer::confirm(through);
	}
}

// Write the failing tick's combat regions and the preceding sixteen ticks retained in the ring.
void pbd::session_runtime::boundary::write_mismatch_bundle(s32 failing)
{
	// session_state::region_ring. Once per run; the first detected mismatch is the one that matters.
	if (engine.session.mismatch_bundle_written || engine.session.region_ring.empty() || failing < 0)
		return;
	engine.session.mismatch_bundle_written = true;
	try
	{
		const auto path = (engine.checkpoint.capture_directory / fmt::format("mismatch-%d.bin", failing)).u8string();
		const std::string filename(path.begin(), path.end());
		pbd::diagnostic_output out(filename, fs::rewrite);
		const bool opened = !!out;
		auto result = pbd::mismatch_bundle::write(out, failing, [&](u32 tick) -> const auto&
			{
				return engine.session.region_ring[tick % 128];
			});
		out.close();
		// The bounded sink returns zero on a short backend write. Query the closed file
		// to include that physical prefix in the reported byte count.
		if (opened)
		{
			std::error_code error;
			const auto bytes = std::filesystem::file_size(std::filesystem::path(std::u8string(path)), error);
			if (!error)
			{
				if (bytes != result.bytes && result.state == pbd::mismatch_bundle::status::complete)
					result.state = pbd::mismatch_bundle::status::partial;
				result.bytes = bytes;
			}
			else
				result.state = pbd::mismatch_bundle::status::unavailable;
		}
		engine.session.mismatch_bundle_result = result;
		if (result.state == pbd::mismatch_bundle::status::complete)
			pbd_session_log.error("Mismatch bundle written for tick %d: %u ticks of combat-region bytes (%s).", failing, result.ticks, path);
		else
			pbd_session_log.error("Mismatch bundle %s for tick %d: %u bytes, %u complete ticks (%s).",
				pbd::mismatch_bundle::name(result.state), failing, result.bytes, result.ticks, path);
	}
	catch (...)
	{
		engine.session.mismatch_bundle_result.state = pbd::mismatch_bundle::status::unavailable;
		pbd_session_log.error("Mismatch bundle unavailable for tick %d.", failing);
	}
}

u32 pbd::session_runtime::write_memdump(const std::filesystem::path& stem,
	const std::vector<std::pair<u64, u64>>* only)
{
	using pbd::memory_dump::range;
	static constexpr std::array<range, 3> everything{
		{{0x10000, 0x30000000}, {0x40000000, 0x50000000}, {0xD0000000, 0xE0000000}}};
	std::span<const range> ranges = everything;
	std::vector<range> listed;
	if (only)
	{
		// A listed range may end at the top of the 32-bit space. Ending it one byte short keeps the same pages, since none
		// starts there.
		for (const auto& [begin, end] : *only)
			listed.push_back({static_cast<u32>(begin), static_cast<u32>(std::min<u64>(end, 0xffffffff))});
		ranges = listed;
	}
	// Executable pages stay out of every dump, since code is not compared state; the file format is unchanged.
	constexpr u64 page = pbd::memory_dump::page_size;
	std::vector<range> data_pages;
	for (const range& area : ranges)
	{
		u64 from = area.begin - area.begin % page;
		for (u64 at = from; at < area.end; at += page)
		{
			if (!vm::check_addr(at, vm::page_executable))
				continue;
			if (from < at)
				data_pages.push_back({static_cast<u32>(from), static_cast<u32>(at)});
			from = at + page;
		}
		if (from < area.end)
			data_pages.push_back({static_cast<u32>(from), area.end});
	}
	const auto bin_utf8 = std::filesystem::path(stem.wstring() + L".bin").u8string();
	pbd::diagnostic_output out(std::string(bin_utf8.begin(), bin_utf8.end()), fs::write_new + fs::isfile);
	return out ? pbd::memory_dump::write_file(out, data_pages).value_or(0) : 0;
}

// The input source record: what each port's injected value really comes from, so a run is never read as
// human-controlled when it was not.
std::string pbd::rollback_session::initial_state_record() const
{
	const auto& f = initial_state();
	std::string scenes = "[";
	for (usz i = 0; i < f.scenes.size(); i++)
		scenes += fmt::format("%s[%u,%u]", i ? "," : "", f.scenes[i].first, f.scenes[i].second);
	return fmt::format("{\"source\":\"%s\",\"input_counter\":%u,\"battle_counter\":%u,\"player_sha256\":\"%s\",\"scenes\":%s]}",
		f.source, f.input_counter, f.battle_counter, f.player_sha256, scenes);
}

std::string pbd::rollback_session::pad_identity() const
{
	const auto escape = [](const std::string& text)
	{
		std::string out = "\"";
		for (const char c : text)
		{
			if (c == '"' || c == '\\')
				out += '\\';
			if (static_cast<unsigned char>(c) < 0x20)
			{
				out += ' ';
				continue;
			}
			out += c;
		}
		return out + "\"";
	};
	std::string pads = "[";
	std::lock_guard lock(pad::g_pad_mutex);
	const auto handler = pad::get_pad_thread(true);
	for (u32 port = 0; port < 2; port++)
	{
		const auto pad = handler ? handler->GetPads()[port] : nullptr;
		const cfg_player* cfg = g_cfg_input.player[port];
		const char* source = !m_match->peer.enabled ? "tape" : port == m_match->peer.role ? (m_match->peer.live.pad_script ? "pad_tape" : m_match->peer.live.enabled ? "live_device" :
																																									   "tape") :
		                                                                                    "network";
		if (port)
			pads += ',';
		pads += fmt::format("{\"port\":%u,\"handler\":%s,\"device\":%s,\"connected\":%s,\"ldd\":%s,\"vid\":%u,\"pid\":%u,\"source\":\"%s\"}",
			port, escape(pad ? fmt::format("%s", pad->m_pad_handler) : std::string("none")), escape(cfg ? cfg->device.to_string() : std::string()),
			json_bool(pad && pad->is_connected()), json_bool(pad && pad->ldd), pad ? u32{pad->m_vendor_id} : 0u, pad ? u32{pad->m_product_id} : 0u, source);
	}
	return pads + ']';
}

// Status is published separately from diagnostic traces and checkpoint/recipe bytes.
bool pbd::rollback_session::write_status(const char* state, const char* reason) noexcept
{
	if (!m_engine || m_engine->status_directory.empty())
		return true;
	try
	{
		const auto& trace = m_engine->trace;
		const auto text = pbd::json::object_writer{}
		                      .string("schema", "pbd-session-status-1")
		                      .value("state", nullable_quoted(state))
		                      .integer("nativeGeneration", m_engine->generation)
		                      .value("reasonCode", nullable_quoted(reason))
		                      .value("checkpointUsable", m_engine->checkpoint_usable ? json_bool(*m_engine->checkpoint_usable) : "null")
		                      .boolean("rawTraceComplete", !trace || (!trace->disabled() && !trace->dropped()))
		                      .integer("rawTraceDropped", trace ? trace->dropped() : 0)
		                      .line();
		const auto file = m_engine->status_directory / (std::string("session-") + state + ".json");
		if (!pbd::spectator_standby::publish(file, text))
		{
			pbd_session_log.error("Session status could not be published (%s).", state);
			return false;
		}
		return true;
	}
	catch (...)
	{
		pbd_session_log.error("Session status publication failed (%s).", state);
		return false;
	}
}

bool pbd::rollback_session::write_header() noexcept
{
	try
	{
		m_engine->header_attempted = true;
		if (m_practice->rewind_quiet || m_spectator->quiet)
		{
			m_engine->header_written = true;
			return true;
		}
		// The words at the input probe slots as loaded; validation compares them with the expected digests.
		std::array<u32, 4> slot_words{};
		for (usz index = 0; index < pcs.size(); index++)
			pbd::guest_code::read_word(pcs[index], slot_words[index]);
		const auto header = fmt::format(
			"{\"type\":\"header\",\"schema\":1,\"source\":\"update_latch\",\"game_id\":\"NPUB30009\","
			"\"unit\":\"main_input_update_invocation\",\"ppu_thread\":%u,\"pcs\":[%u,%u,%u,%u],\"opcodes\":[%u,%u,%u,%u],"
			"\"requested_updates\":%s,\"emulation_generation\":%u,\"initial_validation_passed\":%s,\"setup_failure\":%s,"
			"\"tape_sha256\":%s,\"clock\":\"host_steady_ns_since_latch_init\",\"origin_steady_ns\":%s,\"pads\":%s,\"fixture\":%s}\n",
			pbd::supported_game::main_ppu_id, pcs[0], pcs[1], pcs[2], pcs[3], slot_words[0], slot_words[1], slot_words[2], slot_words[3],
			number_or_null(!m_engine->history.practice_continuous && !m_engine->history.session_continuous && !m_engine->input_sequence.empty(), m_engine->extent()), m_engine->generation, json_bool(m_engine->initial_validation_passed),
			nullable_quoted(m_engine->setup_failure), nullable_quoted(m_engine->input_script_sha256.empty() ? nullptr : m_engine->input_script_sha256.c_str()),
			// The origin on the steady clock (QueryPerformanceCounter in ns on Windows), so host_start_ns can be put on the
		    // same axis as the QPC stamps of ordinary-presentation.csv (boundary -> flip latency in absolute terms).
			std::to_string(std::chrono::duration_cast<std::chrono::nanoseconds>(m_engine->origin.time_since_epoch()).count()), pad_identity(), initial_state_record());
		m_engine->header_written = m_engine->file.write(header.data(), header.size()) == header.size();
		return m_engine->header_written;
	}
	catch (...)
	{
		return false;
	}
}

#include "Emu/PBD/emulator/session/pbd_session_record_writer.h"

pbd::session_runtime::record_writer pbd::rollback_session::make_record_writer()
{
	return record_writer{{.start_index = m_engine->start_index,
							 .session_enabled = m_engine->session.enabled,
							 .quiet = m_practice->rewind_quiet || m_spectator->quiet,
							 .tick = m_engine->checkpoint.tick,
							 .menu_hash_mask = m_engine->session.menu_hash_mask,
							 .directory = m_engine->checkpoint.capture_directory,
							 .origin = m_engine->origin,
							 .history = m_engine->history,
							 .inputs = m_engine->input_sequence,
							 .published = m_engine->published,
							 .written_through = m_engine->written_through,
							 .trace = m_engine->trace.get(),
							 .reason = m_engine->reason,
							 .in_callback = m_engine->in_callback,
							 .last_callback_ns = m_engine->last_callback_ns,
							 .overlay_poll_ns = m_engine->overlay_poll_ns,
							 .foreign_writes = m_engine->foreign_writes,
							 .peer_heard_us = m_match->peer.link.watched_valid_us,
							 .network = m_match->peer.link.recovery,
							 .diagnostic = m_engine->boundary_slot,
							 .pacing = m_engine->pacing,
							 .update_active = m_engine->update_active,
							 .end_index = m_playback->replay.end_index,
							 .taken = m_playback->replay.taken,
							 .file = m_engine->file,
							 .tick_file = m_engine->checkpoint.tick_file,
							 .input_trace = m_match->peer.input_trace.get(),
							 .input_trace_file = m_match->peer.input_trace_file,
							 .rewind_request = m_playback->takeover.rewind_request,
							 .rewind_ack = m_playback->takeover.rewind_ack,
							 .rewind_to = m_playback->takeover.rewind_to,
							 .rewind_from = m_playback->takeover.rewind_from,
							 .rewind_pass = m_playback->takeover.rewind_pass,
							 .rewind_ns = m_playback->takeover.rewind_ns,
							 .rewind_pages = m_playback->takeover.rewind_pages,
							 .rewind_action = m_playback->takeover.rewind_action},
		[this]
		{
			finish(output_failed);
		},
		[this](u32 reason)
		{
			m_playback->match_replay.live.drain();
			// The host may end the process once it learns of the end, so the journal's summary row goes to disk first.
			m_engine->correction.file.finish();
			if (m_match->lobby.channel && !m_match->lobby.channel->flush())
			{
				reason = output_failed;
				m_engine->reason.store(reason);
			}
			write_status("ended", end_code(reason, m_engine->setup_failure, m_engine->guard_failure.load()));
		},
		[this](u64 quiet_ms)
		{
			if (write_peer_stop(m_match->peer, m_engine->checkpoint.capture_directory, "game_stall_timeout", ~0u, ~0u,
					m_match->peer.link.last_valid_us.load(std::memory_order_acquire)))
				pbd_session_log.error("Game stall: no tick boundary for %u ms outside the boundary call while the "
									  "other PC is still heard; host fail-stop requested. %s",
					quiet_ms,
					pbd::shader_build::describe(pbd::shader_build::renderer().read(), pbd::shader_build::steady_ns()));
			return m_match->peer.link.stop_recorded.load(std::memory_order_acquire);
		}};
}

void pbd::rollback_session::write_records() noexcept
{
	try
	{
		make_record_writer().run();
	}
	catch (...)
	{
		finish(output_failed);
		while (m_engine->in_callback.load())
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		m_engine->correction.file.finish();
		write_status("ended", reason_text(output_failed));
		pbd_session_log.error("Update writer failed; injection disabled and output incomplete.");
	}
}
