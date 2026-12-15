#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/input/pbd_match_pad.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"

namespace pbd::session_runtime
{
	struct setup_inputs
	{
		const pbd::configuration::environment& configuration = pbd::configuration::boot();
		const pbd::env::native_char* trace = configuration.find_native("PBD_UPDATE_TRACE");
		const pbd::env::native_char* input = configuration.find_native("PBD_UPDATE_TAPE");
		const pbd::env::native_char* quiet = configuration.find_native("PBD_PRACTICE_REWIND_QUIET");

		fs::file input_file;
	};
} // namespace pbd::session_runtime

void pbd::rollback_session::configure_output(const setup_inputs& sources)
{
	const bool quiet_practice = sources.quiet && *sources.quiet;
	require(!quiet_practice || switch_is(sources.quiet, "1"), "practice_rewind_quiet_invalid");

	const bool quiet_spectator = pbd::spectator::requested_directory().has_value() && !(sources.trace && *sources.trace);
	require((sources.trace && *sources.trace) || quiet_practice || quiet_spectator, "missing_PBD_UPDATE_TRACE");
	const auto render = rsx::get_current_renderer();
	require(render, "session_renderer_missing");
	// The engine and each mode's state live as long as the session; configure() makes them all at once.
	auto engine = std::make_unique<rollback_engine>(render->pbd_pacing, sources.configuration);
	auto practice = std::make_unique<practice_state>();
	auto spectator = std::make_unique<spectator_state>();
	practice->rewind_quiet = quiet_practice;
	spectator->quiet = quiet_spectator;
	if (!quiet_practice && !quiet_spectator)
	{
		const std::filesystem::path output(sources.trace);
		require(output.is_absolute(), "update_trace_requires_absolute_new_path");
		engine->status_directory = output.parent_path();
		const auto output_utf8 = output.u8string();
		const bool opened = engine->file.open(std::string(output_utf8.begin(), output_utf8.end()), fs::write_new + fs::isfile);
		require(opened || engine->launch.direct(), "cannot_create_update_trace_exclusively");
	}
	engine->generation = static_cast<u64>(Emu.GetEmulationIdentifier());
	pbd::character_rule::configure(engine->generation, false);
	engine->origin = session_clock::now();
	m_match = std::make_unique<peer_match>();
	m_spectator = std::move(spectator);
	m_playback = std::make_unique<replay_playback>();
	m_practice = std::move(practice);
	m_engine = std::move(engine);
	require(m_engine->launch.selected != pbd::session_policy::mode::invalid, "session_policy_invalid");
	m_engine->sound_options.configure_environment(m_engine->generation);
}

void pbd::rollback_session::read_input_history(setup_inputs& sources)
{
	require(sources.input && *sources.input, "missing_PBD_UPDATE_TAPE");
	const std::filesystem::path input(sources.input);
	require(input.is_absolute(), "update_tape_requires_absolute_path");
	const auto input_utf8 = input.u8string();
	sources.input_file.open(std::string(input_utf8.begin(), input_utf8.end()), fs::read + fs::isfile);
	require(!!sources.input_file, "cannot_read_update_tape");
	const u64 size = sources.input_file.size();
	require(size <= pbd::update_script_max_bytes, "update_tape_exceeds_64KiB");
	std::string text(static_cast<usz>(size), '\0');
	require(sources.input_file.read(text.data(), text.size()) == size && sources.input_file.size() == size, "update_tape_changed_or_short_read");
	m_engine->input_script_sha256 = hash_hex(text.data(), text.size());
	std::istringstream input_stream(text);
	m_engine->input_sequence = pbd::parse_update_script(input_stream);
	// A held replay is prepared before its file is selected. Cover the file limit and its neutral continuation.
	if (pbd::replay_standby::requested())
		m_engine->input_sequence.resize(std::max<usz>(m_engine->input_sequence.size(), pbd::replay_standby::history_extent));
	m_engine->history.samples.resize(m_engine->input_sequence.size());
	m_engine->history.ticks.resize(m_engine->input_sequence.size());
}

#if defined(_WIN32) || defined(__linux__)
bool pbd::rollback_session::parse_history_index(const char* name, u32& out, const char* message)
{
	const auto text = m_engine->configuration.find_native(name);
	if (!text || !*text)
		return false;
	u32 value = 0;
	require(pbd::env::parse_u32_decimal(text, value) && value < m_engine->input_sequence.size(), message);
	out = value;
	return true;
}

void pbd::rollback_session::configure_input_options()
{
	diagnostic_hooks::configure_input_options(*m_engine);
	// At least one update must follow the first one.
	require(m_engine->start_index + 1 < m_engine->input_sequence.size(), "native_rollback_window_invalid");
	m_engine->published.store(m_engine->start_index);
	m_engine->written_through.store(m_engine->start_index);
	m_engine->next_index = m_engine->start_index;
	if (const auto clock = m_engine->configuration.find_native("PBD_BATTLE_CLOCK"); (clock && *clock) || m_engine->launch.direct())
	{
		require(!clock || switch_is(clock, "1") || switch_is(clock, "2"), "battle_clock_invalid");
		m_engine->battle_clock.version = m_engine->launch.direct() || switch_is(clock, "2") ? 2 : 1;
		m_engine->battle_clock.freq = sys_time_get_timebase_frequency();
		require(m_engine->battle_clock.freq != 0, "battle_clock_frequency_invalid");
		m_engine->battle_clock.enabled = true;
	}
}

void pbd::rollback_session::configure_tick_trace()
{
	if (const auto tick_trace = m_engine->configuration.find_native("PBD_TICK_TRACE"); (tick_trace && *tick_trace) || m_practice->rewind_quiet || m_spectator->quiet)
	{
		// Tick frame counters and enforced hashes remain active without formatting a diagnostic trace.
		const bool tick_output = !m_practice->rewind_quiet && !m_spectator->quiet;
		// Practice and spectator runs have no peer, so the diagnostic effect hash would default on; they switch it off here.
		if (const auto effect = m_engine->configuration.find_native("PBD_TICK_EFFECT_HASH"); effect && *effect)
			m_engine->checkpoint.effect_hash = switch_is(effect, "0") ? 0 : 1;
		const std::filesystem::path tick_path = tick_output ? std::filesystem::path(tick_trace) : std::filesystem::path();
		require(!tick_output || tick_path.is_absolute(), "tick_trace_requires_absolute_new_path");
		const auto rollback = diagnostic_switch(m_engine->configuration, "PBD_NATIVE_ROLLBACK_STATE");
		// A tick trace excludes a resumed capture and its rollback state; under LLVM its rollback features are allowed
		// only with write capture (checked below).
		require(!m_engine->start_index && !(rollback && *rollback), "tick_boundary_requires_plain_static_run");
		if (tick_output && m_engine->launch.direct())
		{
			m_engine->checkpoint.tick_hold_index = pbd::session_policy::hold_index;
			m_engine->checkpoint.tick_hold_ms = 1;
		}
		else if (tick_output)
			require(parse_history_index("PBD_TICK_HOLD_INDEX", m_engine->checkpoint.tick_hold_index, "tick_hold_index_invalid") &&
						m_engine->checkpoint.tick_hold_index + 1 < m_engine->input_sequence.size(),
				"tick_hold_index_invalid");
		else
			m_engine->checkpoint.tick_hold_index = 0;
		if (const auto ms = m_engine->configuration.find_native("PBD_TICK_HOLD_MS"); ms && *ms && !m_engine->launch.direct())
		{
			u32 value = 0;
			require(pbd::env::parse_u32_decimal(ms, value) && value >= 1 && value <= 1000, "tick_hold_ms_invalid");
			m_engine->checkpoint.tick_hold_ms = static_cast<u32>(value);
		}
		if (tick_output)
		{
			const auto tick_utf8 = tick_path.u8string();
			const bool opened = m_engine->checkpoint.tick_file.open(std::string(tick_utf8.begin(), tick_utf8.end()), fs::write_new + fs::isfile);
			require(opened || m_engine->launch.direct(), "cannot_create_tick_trace_exclusively");
		}
		m_engine->checkpoint.tick = true;
		configure_page_set();
		configure_checkpoint_checks();
		configure_initial_state();
		configure_replay_modes();
		configure_session();
		session_runtime::configure_match_replay(*m_engine, *m_playback);
		configure_practice();
		if (m_engine->launch.direct() || switch_is(diagnostic_switch(m_engine->configuration, "PBD_REPLAY_VBLANK"), "1"))
		{
			// Catch-up presentation pacing for corrections; meaningless without the checkpoint ring.
			require(!m_engine->checkpoint.ring.empty(), "replay_vblank_requires_ring");
			m_playback->replay.vblank = true;
		}
		diagnostic_hooks::configure_ledger(*m_engine);
		configure_peer();
		if (m_practice->rewind && !m_match->peer.enabled)
		{
			// Practice with Input Delay Frames: the throw break rule shifts the player's break presses back by the delay.
			const auto value = pbd::throw_break::read_setting(m_engine->configuration.find("PBD_THROW_BREAK"));
			require(value != pbd::throw_break::setting::invalid, "throw_break_switch_invalid");
			const auto tech = pbd::throw_break::read_setting(diagnostic_text(m_engine->configuration, "PBD_THROW_BREAK_TECH_ROLLS"));
			require(tech != pbd::throw_break::setting::invalid, "throw_break_switch_invalid");
			m_engine->throw_break.configure_practice(value, tech);
		}
		diagnostic_hooks::configure_correct_at(*m_engine, *m_match);
	}
}

#endif

void pbd::rollback_session::validate_dispatch_modes(const std::array<ppu_intrp_func_t, 4>& originals, bool compiled)
{
	if (m_playback->replay.takeover_fast)
	{
		const bool replay_mode = (m_playback->replay.session_replay || pbd_direct_match::requested()) &&
		                         !m_match->peer.enabled && m_playback->replay.controls;
		const bool practice_mode = m_practice->rewind && m_engine->session.enabled && !m_match->peer.enabled &&
		                           !m_playback->replay.session_replay && !m_playback->replay.controls;
		require(replay_mode || practice_mode, "fast_takeover_requires_replay_or_practice_session");
		require(m_engine->checkpoint.capture_tick_state && m_engine->checkpoint.ring.empty(),
			"fast_takeover_requires_fault_probe_without_ring");
		// Game-owned pages inside the RSX I/O aperture belong to the restored object graph;
		// omitting those spans splits it across restored and live pages.
		require(!m_engine->undo.armed_io_spans.empty(), "fast_takeover_requires_session_undo_admit_spans");
	}
	require(!m_playback->takeover.audit || m_playback->replay.takeover_fast, "takeover_audit_requires_fast_mode");
	// LLVM restores need write-fault capture, which a page set brings, because compiled stores bypass interpreter tracking.
	const bool compiled_capture = compiled && m_engine->checkpoint.capture_tick_state;
	require(!compiled || compiled_capture || (m_engine->checkpoint.ring.empty() && !m_engine->correction.active),
		"tick_rollback_requires_static_interpreter_or_compiled_capture");
	diagnostic_hooks::validate(*m_engine, !compiled || compiled_capture);
	// Peer mode corrects from transport inputs and shares the compiled capture requirement.
	require(!compiled || compiled_capture || !m_match->peer.enabled,
		"compiled_peer_requires_capture");
	if (!compiled)
		for (auto original : originals)
			require(!!original, "missing_original_dispatch_handler");
}

void pbd::rollback_session::configure_local_modes()
{
	// A replay boots the game fresh, so power-on is not its start state: its checks run once the boot reaches VS select
	// (pbd_replay_boot.cpp wait_for_replay_boot), before any recorded input is applied.
	if (!pbd_direct_match::requested())
	{
		try
		{
			session_runtime::check_start_state(*m_engine);
			m_engine->checkpoint_usable = true;
		}
		catch (const session_error&)
		{
			m_engine->checkpoint_usable = false;
			throw;
		}
	}
	if (m_match->peer.enabled && m_match->peer.live.enabled)
	{
		// Live controller: the owned port must be a real, connected device. A Null slot, an SDL device that was not
		// found ("Adding empty device") or a virtual pad would run the session with no human input. Fails closed.
		bool notice = false;
		const auto ready = pbd::match_pad::await_connection([&]
			{
				std::lock_guard lock(pad::g_pad_mutex);
				if (const auto handler = pad::get_pad_thread(true))
				{
					const auto& pad = handler->GetPads()[m_match->peer.role];
					return pad && pad->is_connected() && !pad->ldd && pad->m_pad_handler != pad_handler::null;
				}
				return false;
			},
			[&]
			{
				return Emu.IsStopped() || (!m_engine->stop_file.empty() && fs::is_file(m_engine->stop_file));
			},
			[&]
			{
				if (!notice)
				{
					notice = true;
					pbd::session_wait::controller_wanted().store(true, std::memory_order_release);
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(25));
			});
		pbd::session_wait::controller_wanted().store(false, std::memory_order_release);
		require(ready == pbd::match_pad::connection_result::ready,
			ready == pbd::match_pad::connection_result::cancelled ? "match_controller_wait_cancelled" : "match_controller_wait_timeout");
	}
	if (!m_match->lobby.match_standby)
		session_runtime::configure_live_recording(*m_engine, *m_match, *m_playback, *m_practice);
	require(m_engine->direct_match.configure(m_engine->generation,
				m_engine->session.enabled && m_engine->round_lifecycle && !m_match->peer.enabled && !m_playback->replay.session_replay &&
					!m_practice->rewind &&
					!m_engine->correction.active && !m_match->lobby.set &&
					m_engine->start_index == 0,
				m_engine->session.seed),
		"direct_match_configuration_invalid");
	if (m_engine->direct_match.enabled() && !m_engine->direct_match.live_inputs())
	{
		const char* refusal = configure_throw_break_playback();
		require(!refusal, refusal);
	}
	if (switch_is(m_engine->configuration.find_native("PBD_PRACTICE_ROLLING"), "1"))
	{
		require(m_practice->rewind && m_engine->session.enabled && m_engine->round_lifecycle && !m_match->peer.enabled && !m_playback->replay.session_replay && !m_playback->replay.controls &&
					!m_engine->correction.active && !diagnostic_hooks::experiment_active(*m_engine) && !m_engine->checkpoint.late_index &&
					!m_engine->session.mask_start && !m_engine->session.start_skip && m_engine->start_index == 0,
			"practice_rolling_requires_isolated_ordinary_practice");
		m_engine->history.practice_continuous = true;
		// Continuous Practice keeps 2048 history slots; spectator history keeps the input count declared at startup.
		m_engine->history.samples.resize(2048);
		m_engine->history.ticks.resize(2048);
	}
}

void pbd::rollback_session::write_setup_headers()
{
	const bool local_replay = m_engine->session.enabled && !m_match->peer.enabled &&
	                          !m_engine->history.session_continuous &&
	                          (m_playback->replay.session_replay || pbd_direct_match::requested());
	if (local_replay)
		m_engine->history.extend(m_engine->extent(), m_playback->match_replay.requested, true);
	require(m_engine->input_sequence.size() <= max_updates || m_engine->history.session_history_rolling || local_replay,
		"long_history_requires_peer_session");
	m_engine->initial_validation_passed = true;
	const bool header = write_header();
	require(header || m_engine->launch.direct(), "header_write_failed");
	if (m_engine->checkpoint.tick && !m_practice->rewind_quiet && !m_spectator->quiet)
	{
		const auto& w = battle_counter_addresses;
		const auto tick_header = fmt::format(
			"{\"type\":\"header\",\"schema\":1,\"source\":\"tick_boundary\",\"game_id\":\"NPUB30009\",\"unit\":\"battle_update_call\","
			"\"update_entry_pc\":%u,\"update_return_pc\":%u,\"boundary_pc\":%u,\"witness_addresses\":[%u,%u,%u,%u,%u],"
			"\"hold_index\":%u,\"hold_ms\":%u,\"hold_scope\":\"owner_ppu_only\",\"emulation_generation\":%u,\"combat_hash\":\"combat-v4-p8c0-libc140\","
			"\"hash_definition\":{\"version\":4,\"id\":\"combat-v4-p8c0-libc140\",\"session\":%s,\"round_lifecycle\":%s}}\n",
			0x15458, 0x50bac, pcs[0], w[0], w[1], w[2], w[3], w[4], m_engine->checkpoint.tick_hold_index, m_engine->checkpoint.tick_hold_ms, m_engine->generation,
			m_engine->session.enabled ? "true" : "false", m_engine->round_lifecycle ? "true" : "false");
		const bool written = m_engine->checkpoint.tick_file.write(tick_header.data(), tick_header.size()) == tick_header.size();
		require(written || m_engine->launch.direct(), "tick_header_write_failed");
	}
}

void pbd::rollback_session::start_session_workers(const std::array<ppu_intrp_func_t, 4>& originals)
{
	pbd_session_log.notice("Preparing input history for %u guarded updates; continuous peers retain a rolling window.", m_engine->extent());
	prepare_undo_capture();
	for (u32 index = 0; index < originals.size(); index++)
		m_originals[index].store(originals[index]);
	m_engine->pacing.credits.store(0);
	m_engine->pacing.armed.store(m_playback->replay.vblank ? 1u : 0u);
	m_engine->pacing.slew_us.store(0);
	m_engine->pacing.markers_missed.store(0);
	m_engine->pacing.exact.store(m_engine->correction.withhold_exact && m_engine->correction.replay_skip_draws ? 1u : 0u);
	// PBD_NET_OVERLAY: publish the stats block only when the connection line may show (decided once per process, off by default).
	m_engine->live_stats = pbd::live_stats::publishing();
	if (m_engine->live_stats)
	{
		const u32 ledger_delay = diagnostic_hooks::ledger_delay(*m_engine);
		m_engine->live_pub.configure({m_practice->rewind    ? pbd::live_stats::mode_practice :
									  m_match->peer.enabled ? (m_engine->session.enabled ? pbd::live_stats::mode_session : pbd::live_stats::mode_peer) :
									  ledger_delay          ? pbd::live_stats::mode_rolling :
															  pbd::live_stats::mode_straight,
			m_match->peer.role, m_match->peer.session,
			m_match->peer.enabled ? m_match->peer.input_delay : ledger_delay, m_match->peer.max_prediction, m_match->peer.enabled ? m_match->peer.delay : ledger_delay,
			m_match->peer.enabled && m_match->peer.link.relayed});
	}
	m_engine->active.store(true);
	m_engine->writer = std::thread([this]
		{
			write_records();
		});
#if defined(_WIN32) || defined(__linux__)
	session_runtime::start_peer_receiver(*m_engine, *m_match);
#endif
}

void pbd::rollback_session::abort_setup()
{
	if (m_engine)
		write_status("failed", m_engine->setup_failure ? m_engine->setup_failure : "setup_failed");
	if (m_engine)
		m_engine->active.store(false);
	for (auto& original : m_originals)
		original.store(nullptr);
	finish(setup_failed);
	const bool writer_started = m_engine && m_engine->writer.joinable();
	if (m_engine)
	{
		// Dispatch slots were never installed. Stop any partial worker startup before releasing its shared socket.
		m_match->peer.rx.stop.store(true, std::memory_order_release);
		if (m_match->peer.rx.thread.joinable())
			m_match->peer.rx.thread.join();
		if (writer_started)
			m_engine->writer.join();
#if defined(_WIN32) || defined(__linux__)
		m_match->peer.link.release_transport();
#endif
	}
	if (m_engine && m_engine->file)
	{
		// A failed/partial header must remain available for diagnosis; do not append a
		// second header to the same file. Never retry an attempted header write.
		if (!m_engine->header_attempted)
			write_header();
		if (m_engine->header_written && !writer_started)
			write_records();
	}
}

bool pbd::rollback_session::configure(const std::array<ppu_intrp_func_t, 4>& originals, const char* dispatch_failure, bool compiled) noexcept
{
	if (!pbd::session_mode::rollback_input())
		return false;
	std::lock_guard setup_lock(m_setup_mutex);
	if (m_stopping || m_engine)
		return false;
	try
	{
		setup_inputs sources;
		configure_output(sources);
		read_input_history(sources);
#if defined(_WIN32) || defined(__linux__)
		configure_input_options();
		configure_tick_trace();
#else
		require(false, "session_platform_not_available");
#endif
		configure_watch_channels();
		require(!dispatch_failure, dispatch_failure);
		validate_dispatch_modes(originals, compiled);
		configure_local_modes();
		write_setup_headers();
		start_session_workers(originals);
		require(write_status("ready", nullptr), "session_ready_publication_failed");
		return true;
	}
	catch (const session_error& error)
	{
		if (m_engine)
			m_engine->setup_failure = error.message ? error.message : "setup_guard_failed";
		pbd_session_log.error("Disabled: %s", error.message ? error.message : "setup_guard_failed");
	}
	catch (const pbd::update_script_error& error)
	{
		if (m_engine)
			m_engine->setup_failure = error.message;
		pbd_session_log.error("Disabled by update-tape parser: %s", error.message);
	}
	catch (...)
	{
		if (m_engine)
			m_engine->setup_failure = "setup_path_allocation_or_worker_failure";
		pbd_session_log.error("Disabled after update-latch path, allocation, or worker startup failure.");
	}
	abort_setup();
	return false;
}
