// The session's own records: the match summary, memory dumps, the input source, the status files, and the trace header
// and the writer thread.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_memory_dump_native.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/emulator/session/pbd_session_record_writer.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_json_words.h"
#include "Emu/PBD/emulator/session/pbd_end_codes.h"
#include <functional>
#include "rpcs3_version.h"
#include "Emu/PBD/core/display/pbd_shader_build.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/Io/pad_config.h"
#include "Input/pad_thread.h"

using namespace pbd::session_runtime;

void pbd::session_runtime::finish_match_summary(rollback_engine& engine, const peer_state& peer, bool completed)
{
	if (!engine.match_summary.active)
		return;
	const auto foreign = engine.writes.finish_match();
	const auto build = rpcs3::get_verbose_version();
	const auto text = pbd::match_summary::row(engine.match_summary,
		{peer.delay.input_delay, peer.delay.automatic && peer.delay.forced < 0, peer.delay.allow_auto_zero,
			peer.rtt.ring, peer.rtt.ring_count, build, foreign,
			peer.delay.per_seat ? std::optional<u32>{peer.delay.opponent_delay} : std::nullopt, peer.delay.mismatch,
			peer.delay.lead_short, peer.live.forced, peer.live.predrops},
		completed);
	engine.match_summary.active = false;
	if (engine.session.enabled && !engine.status_directory.empty() &&
		!engine.match_summary_file.append(engine.status_directory / "match-summaries.jsonl", text))
		pbd_session_log.error("Match summary row could not be appended.");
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
	const auto bin_utf8 = pbd::env::to_utf8(std::filesystem::path(stem.wstring() + L".bin"));
	pbd::diagnostic_output out(bin_utf8, fs::write_new + fs::isfile);
	return out ? pbd::memory_dump::write_file(out, data_pages).value_or(0) : 0;
}

// What the run's first frames were checked against.
std::string pbd::rollback_session::initial_state_record() const
{
	const auto& f = m_engine->start;
	std::string scenes = "[";
	for (usz i = 0; i < f.scenes.size(); i++)
		scenes += fmt::format("%s[%u,%u]", i ? "," : "", f.scenes[i].first, f.scenes[i].second);
	return pbd::json::object_writer{}
	    .string("source", f.source)
	    .integer("input_counter", f.input_counter)
	    .integer("battle_counter", f.battle_counter)
	    .string("player_sha256", f.player_sha256)
	    .value("scenes", scenes + "]")
	    .text();
}

// What each port's input really comes from, so that a scripted run is never read as one that a person played.
std::string pbd::rollback_session::pad_identity() const
{
	// A pad record writes a control byte in a handler or device name as a space.
	const auto printable = [](std::string text)
	{
		for (char& c : text)
			if (static_cast<unsigned char>(c) < 0x20)
				c = ' ';
		return text;
	};
	const auto source_of = [&](u32 port)
	{
		const auto& peer = m_match->peer;
		if (!peer.enabled)
			return "tape";
		if (port != peer.role)
			return "network";
		if (peer.live.pad_script)
			return "pad_tape";
		return peer.live.enabled ? "live_device" : "tape";
	};
	std::string pads = "[";
	std::lock_guard lock(pad::g_pad_mutex);
	const auto handler = pad::get_pad_thread(true);
	for (u32 port = 0; port < 2; port++)
	{
		const auto pad = handler ? handler->GetPads()[port] : nullptr;
		const cfg_player* cfg = g_cfg_input.player[port];
		if (port)
			pads += ',';
		pads += pbd::json::object_writer{}
		            .integer("port", port)
		            .string("handler", printable(pad ? fmt::format("%s", pad->m_pad_handler) : std::string("none")))
		            .string("device", printable(cfg ? cfg->device.to_string() : std::string()))
		            .boolean("connected", pad && pad->is_connected())
		            .boolean("ldd", pad && pad->ldd)
		            .integer("vid", pad ? u32{pad->m_vendor_id} : 0u)
		            .integer("pid", pad ? u32{pad->m_product_id} : 0u)
		            .string("source", source_of(port))
		            .text();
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
		                      .value("checkpointUsable", m_start_state_usable ? json_bool(*m_start_state_usable) : "null")
		                      .boolean("rawTraceComplete", !trace || (!trace->disabled() && !trace->dropped()))
		                      .integer("rawTraceDropped", trace ? trace->dropped() : 0)
		                      .line();
		const auto file = m_engine->status_directory / (std::string("session-") + state + ".json");
		if (!pbd::launcher_files::publish(file, text))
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
		m_header_attempted = true;
		if (m_practice->quiet || m_spectator->quiet)
		{
			m_header_written = true;
			return true;
		}
		// The words at the input probe slots as loaded; validation compares them with the expected digests.
		std::array<u32, 4> slot_words{};
		for (usz index = 0; index < pcs.size(); index++)
			pbd::guest_memory::read(pcs[index], slot_words[index]);
		const bool requested = !m_engine->rows.practice_continuous && !m_engine->rows.session_continuous && !m_engine->rows.inputs.empty();
		const auto header = pbd::json::object_writer{}
		                        .string("type", "header")
		                        .integer("schema", 1)
		                        .string("source", "update_latch")
		                        .string("game_id", pbd::supported_game::title_id)
		                        .string("unit", "main_input_update_invocation")
		                        .integer("ppu_thread", pbd::supported_game::main_ppu_id)
		                        .integer_array("pcs", pcs)
		                        .integer_array("opcodes", slot_words)
		                        .value("requested_updates", number_or_null(requested, m_engine->rows.extent()))
		                        .integer("emulation_generation", m_engine->generation)
		                        .boolean("initial_validation_passed", m_setup_validated)
		                        .value("setup_failure", nullable_quoted(m_engine->setup_failure))
		                        .value("tape_sha256", nullable_quoted(m_engine->input_script_sha256.empty() ? nullptr : m_engine->input_script_sha256.c_str()))
		                        .string("clock", "host_steady_ns_since_latch_init")
		                        // The origin on the steady clock (QueryPerformanceCounter in ns on Windows), so host_start_ns can be put on
		                        // the same axis as the QPC stamps of ordinary-presentation.csv (boundary -> flip latency in absolute terms).
		                        .integer("origin_steady_ns", std::chrono::duration_cast<std::chrono::nanoseconds>(m_engine->origin.time_since_epoch()).count())
		                        .value("pads", pad_identity())
		                        .value("fixture", initial_state_record())
		                        .line();
		m_header_written = m_engine->file.write(header.data(), header.size()) == header.size();
		return m_header_written;
	}
	catch (...)
	{
		pbd_session_log.error("Session header not written: %s", pbd::current_exception_text());
		return false;
	}
}

pbd::session_runtime::record_writer pbd::rollback_session::make_record_writer()
{
	auto& engine = *m_engine;
	auto& takeover = m_playback->takeover;
	auto& peer = m_match->peer;
	record_writer::source data{
		.settings = {
			.session_enabled = engine.session.enabled,
			.quiet = m_practice->quiet || m_spectator->quiet,
			.tick = engine.checkpoint.tick,
			.menu_hash_mask = engine.session.menu_hash_mask,
			.end_index = diagnostic_hooks::replay_end_index(engine),
			.directory = engine.checkpoint.capture_directory,
			.origin = engine.origin,
		},
		.shared = {
			.written_through = engine.written_through,
			.reason = engine.reason,
			.callback = engine.callback,
			.peer_heard_us = peer.link.watched_valid_us,
			.stop_file = engine.stop_file,
			.foreign_writes = engine.writes.foreign(),
			.network = peer.link.recovery,
			.diagnostic = engine.boundary_slot,
			.pacing = engine.pacing,
			.trace = engine.trace.get(),
		},
		.rows = engine.rows,
		.rewind = {
			.request = takeover.rewind_request,
			.ack = takeover.rewind_ack,
			.to = takeover.rewind_to,
			.from = takeover.rewind_from,
			.pass = takeover.rewind_pass,
			.ns = takeover.rewind_ns,
			.pages = takeover.rewind_pages,
			.action = takeover.rewind_action,
		},
		.ending = {.update_active = engine.update_active, .taken = m_playback->replay.taken},
		.files = {.updates = engine.file, .ticks = engine.checkpoint.tick_file},
	};
	return record_writer{std::move(data),
		[this]
		{
			finish(output_failed);
		},
		[this](u32 reason)
		{
			// The owner may be sending already, which this waits for, or may not have come to it yet.
			send_session_end(reason);
		},
		[this](u32 reason)
		{
			m_playback->match_replay.live.drain();
			// The journal's summary row goes to disk first too.
			m_engine->correction.file.finish();
			if (m_match->lobby.channel && !m_match->lobby.channel->flush())
			{
				reason = output_failed;
				m_engine->reason.store(reason);
			}
			if (m_spectator->channel)
				m_spectator->channel->flush();
			write_status("ended", end_code(reason, m_engine->setup_failure, m_engine->guard_failure.load()));
		},
		[this](u64 quiet_ms)
		{
			const auto last_heard = m_match->peer.link.last_valid_us.load(std::memory_order_acquire);
			if (write_peer_stop(m_match->peer.link, m_match->peer.role, m_match->peer.session, m_engine->checkpoint.capture_directory,
					"game_stall_timeout", ~0u, ~0u, last_heard))
			{
				const auto shaders = pbd::shader_build::renderer().read();
				pbd_session_log.error("Game stall: no tick boundary for %u ms outside the boundary call "
									  "while the other PC is still heard; host fail-stop requested. %s",
					quiet_ms, pbd::shader_build::describe(shaders, pbd::steady_ns()));
			}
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
		while (m_engine->callback.inside())
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		m_engine->correction.file.finish();
		write_status("ended", reason_text(output_failed));
		pbd_session_log.error("Update writer failed; injection disabled and output incomplete.");
	}
}
