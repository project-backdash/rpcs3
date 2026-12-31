#include "stdafx.h"
#include "util/vm.hpp"
#include "Emu/Cell/lv2/sys_time.h"
#include "Emu/PBD/emulator/peer/pbd_peer_configuration.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/input/pbd_match_pad.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Input/pad_thread.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"
#include "Emu/System.h"
#include "Emu/RSX/RSXThread.h"

#include <sstream>

using namespace pbd::session_runtime;

namespace pbd::session_runtime
{
	struct setup_inputs
	{
		const pbd::configuration::environment& configuration = pbd::configuration::boot();
		const pbd::env::native_char* trace = configuration.find_native("PBD_UPDATE_TRACE");
		const pbd::env::native_char* input = configuration.find_native("PBD_UPDATE_TAPE");

		fs::file input_file;
	};
} // namespace pbd::session_runtime

void pbd::rollback_session::configure_output(const setup_inputs& sources)
{
	// Practice keeps the tick history for rewind without writing update or tick traces.
	const bool practice_rewind = sources.configuration.launch().practice_rewind;
	const bool quiet_spectator = pbd::spectator::requested_directory().has_value() && !(sources.trace && *sources.trace);
	require((sources.trace && *sources.trace) || practice_rewind || quiet_spectator, "missing_pbd_update_trace");
	const auto render = rsx::get_current_renderer();
	require(render, "session_renderer_missing");
	// The engine and each mode's state live as long as the session; configure() makes them all at once.
	auto engine = std::make_unique<rollback_engine>(render->pbd_pacing, sources.configuration);
	auto practice = std::make_unique<practice_state>();
	auto spectator = std::make_unique<spectator_state>();
	spectator->quiet = quiet_spectator;
	if (!practice_rewind && !quiet_spectator)
	{
		const std::filesystem::path output(sources.trace);
		require(output.is_absolute(), "update_trace_requires_absolute_new_path");
		engine->status_directory = output.parent_path();
		const auto output_utf8 = pbd::env::to_utf8(output);
		const bool opened = engine->file.open(output_utf8, fs::write_new + fs::isfile);
		require(opened || engine->optional_trace(), "cannot_create_update_trace_exclusively");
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
	require(sources.input && *sources.input, "missing_pbd_update_tape");
	const std::filesystem::path input(sources.input);
	require(input.is_absolute(), "update_tape_requires_absolute_path");
	const auto input_utf8 = pbd::env::to_utf8(input);
	// As with the launcher's other start files, a program that holds this one for a moment costs only the wait.
	pbd::launcher_files::setup_step([&]
		{
			return sources.input_file.open(input_utf8, fs::read + fs::isfile) ? fs::error::ok : fs::g_tls_error;
		},
		[](fs::error error)
		{
			return error == fs::error::acces;
		},
		pbd::launcher_files::continue_setup, std::chrono::steady_clock::now);
	require(!!sources.input_file, "cannot_read_update_tape");
	const u64 size = sources.input_file.size();
	require(size <= pbd::update_script_max_bytes, "update_tape_exceeds_64kib");
	std::string text(static_cast<usz>(size), '\0');
	require(sources.input_file.read(text.data(), text.size()) == size && sources.input_file.size() == size, "update_tape_changed_or_short_read");
	m_engine->input_script_sha256 = hash_hex(text.data(), text.size());
	std::istringstream input_stream(text);
	m_engine->rows.inputs = pbd::parse_update_script(input_stream);
	// A held replay is prepared before its file is selected. Cover the file limit and its neutral continuation.
	if (pbd::replay_standby::requested())
		m_engine->rows.inputs.resize(std::max<usz>(m_engine->rows.inputs.size(), pbd::replay_standby::history_extent));
	m_engine->rows.samples.resize(m_engine->rows.inputs.size());
	m_engine->rows.ticks.resize(m_engine->rows.inputs.size());
}

#if defined(_WIN32) || defined(__linux__)
void pbd::rollback_session::configure_input_options()
{
	diagnostic_hooks::configure_input_options(*m_engine);
	if (const auto clock = m_engine->configuration.find_native("PBD_BATTLE_CLOCK"); (clock && *clock) || m_engine->launch.direct())
	{
		require(!clock || switch_is(clock, "1") || switch_is(clock, "2"), "battle_clock_invalid");
		const u64 frequency = sys_time_get_timebase_frequency();
		require(frequency != 0, "battle_clock_frequency_invalid");
		m_engine->battle_clock.enable(m_engine->launch.direct() || switch_is(clock, "2") ? 2 : 1, frequency);
	}
}

void pbd::rollback_session::configure_tick_session()
{
	// Tick records run when a tick trace is written, and in a Practice rewind or a quiet spectator run, which keep
	// the records without the trace. The checkpoints, replays, session, Practice and peer modes all run on them.
	const auto tick_trace = m_engine->configuration.find_native("PBD_TICK_TRACE");
	if (!(tick_trace && *tick_trace) && !m_engine->configuration.launch().practice_rewind && !m_spectator->quiet)
		return;
	configure_tick_trace(tick_trace);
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
	session_runtime::configure_peer(*m_engine, *m_match, *m_playback, *m_practice);
	if (m_practice->enabled && !m_match->peer.enabled)
	{
		// Practice with Input Delay Frames: the throw break rule shifts the player's break presses back by the delay.
		const auto value = pbd::throw_break::read_setting(m_engine->configuration.find("PBD_THROW_BREAK"));
		require(value != pbd::throw_break::setting::invalid, "throw_break_switch_invalid");
		m_engine->throw_break.configure_practice(value);
	}
	diagnostic_hooks::configure_correct_at(*m_engine, m_match->peer.enabled);
}

void pbd::rollback_session::configure_tick_trace(const pbd::env::native_char* path)
{
	// Tick frame counters and enforced hashes remain active without formatting a diagnostic trace.
	const bool tick_output = !m_engine->configuration.launch().practice_rewind && !m_spectator->quiet;
	const std::filesystem::path tick_path = tick_output ? std::filesystem::path(path) : std::filesystem::path();
	require(!tick_output || tick_path.is_absolute(), "tick_trace_requires_absolute_new_path");
	if (tick_output)
	{
		const auto tick_utf8 = pbd::env::to_utf8(tick_path);
		const bool opened = m_engine->checkpoint.tick_file.open(tick_utf8, fs::write_new + fs::isfile);
		require(opened || m_engine->optional_trace(), "cannot_create_tick_trace_exclusively");
	}
}

#endif

void pbd::rollback_session::validate_dispatch_modes(const std::array<ppu_intrp_func_t, 4>& originals, bool compiled)
{
	if (m_playback->replay.takeover_fast)
	{
		const bool replay_mode = (m_playback->replay.session_replay || pbd::direct_match::requested()) &&
		                         !m_match->peer.enabled && m_playback->replay.controls;
		const bool practice_mode = m_practice->enabled && m_engine->session.enabled && !m_match->peer.enabled &&
		                           !m_playback->replay.session_replay && !m_playback->replay.controls;
		require(replay_mode || practice_mode, "fast_takeover_requires_replay_or_practice_session");
		require(!m_engine->checkpoint.pages.empty() && m_engine->checkpoint.ring.empty(),
			"fast_takeover_requires_fault_probe_without_ring");
		// Game-owned pages inside the RSX I/O aperture belong to the restored object graph;
		// omitting those spans splits it across restored and live pages.
		require(!m_engine->writes.rules.armed_io_spans.empty(), "fast_takeover_requires_session_undo_admit_spans");
	}
	// LLVM restores need write-fault capture, which a page set brings, because an ordinary store reports nothing.
	const bool compiled_capture = compiled && !m_engine->checkpoint.pages.empty();
	require(!compiled || compiled_capture || (m_engine->checkpoint.ring.empty() && !m_engine->correction.enabled),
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
	if (!pbd::direct_match::requested())
	{
		try
		{
			session_runtime::check_start_state(*m_engine);
			m_start_state_usable = true;
		}
		catch (const session_error&)
		{
			m_start_state_usable = false;
			throw;
		}
	}
	if (m_match->peer.enabled && m_match->peer.live.enabled)
	{
		// Live controller: the owned port must be a real, connected device. A Null slot, an SDL device that was not
		// found ("Adding empty device") or a virtual pad would run the session with no human input. Fails closed.
		const auto ready = pbd::match_pad::await_player([&]
			{
				std::lock_guard lock(pad::g_pad_mutex);
				if (const auto handler = pad::get_pad_thread(true))
				{
					const auto& pad = handler->GetPads()[m_match->peer.role];
					return pad && pad->is_connected() && !pad->ldd && pad->m_pad_handler != pad_handler::null;
				}
				return false;
			},
			[]
			{
				std::lock_guard lock(pad::g_pad_mutex);
				const auto handler = pad::get_pad_thread(true);
				return handler && handler->controller_asleep();
			},
			[&]
			{
				// No record writer runs yet to look for the file.
				m_engine->stop_file.look();
				return Emu.IsStopped() || m_engine->stop_file.written();
			},
			[]
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(25));
			},
			[&](bool wanted)
			{
				pbd::launcher_files::controller_wait(m_engine->status_directory, m_engine->generation, m_match->peer.session, m_match->peer.role, wanted);
			});
		require(ready == pbd::match_pad::connection_result::ready,
			ready == pbd::match_pad::connection_result::cancelled ? "match_controller_wait_cancelled" : "match_controller_wait_timeout");
	}
	if (!m_match->lobby.match_standby)
		session_runtime::configure_live_recording(*m_engine, *m_match, *m_playback, *m_practice);
	// Rounds in a row on this PC alone, with no recorded session and no corrections: what a direct replay and rolling Practice
	// both stand on.
	const bool local_session = m_engine->session.enabled && m_engine->round_lifecycle && !m_match->peer.enabled &&
	                           !m_playback->replay.session_replay && !m_engine->correction.enabled;
	const bool replay_accepted = m_engine->direct_match.configure(m_engine->generation,
		local_session && !m_practice->enabled && !m_match->lobby.set, m_engine->session.seed);
	require(replay_accepted, m_engine->direct_match.refusal());
	if (m_engine->direct_match.enabled() && !m_engine->direct_match.live_inputs())
		session_runtime::configure_throw_break_playback(m_engine->direct_match, m_engine->throw_break, m_match->peer.enabled, *m_practice, *m_spectator);
	if (switch_is(m_engine->configuration.find_native("PBD_PRACTICE_ROLLING"), "1"))
	{
		const bool start_untouched = !m_engine->session.mask_start && !m_engine->session.start_skip;
		require(local_session && m_practice->enabled && !m_playback->replay.controls && start_untouched && !diagnostic_hooks::experiment_active(*m_engine),
			"practice_rolling_requires_isolated_ordinary_practice");
		m_engine->rows.practice_continuous = true;
		// Continuous Practice keeps 2048 history slots; spectator history keeps the input count declared at startup.
		m_engine->rows.samples.resize(2048);
		m_engine->rows.ticks.resize(2048);
	}
}

void pbd::rollback_session::write_setup_headers()
{
	const bool local_replay = m_engine->session.enabled && !m_match->peer.enabled &&
	                          !m_engine->rows.session_continuous &&
	                          (m_playback->replay.session_replay || pbd::direct_match::requested());
	if (local_replay)
		m_engine->rows.extend(m_playback->match_replay.requested, true);
	require(m_engine->rows.inputs.size() <= max_updates || m_engine->rows.session_history_rolling || local_replay,
		"long_history_requires_peer_session");
	m_setup_validated = true;
	const bool header = write_header();
	require(header || m_engine->optional_trace(), "header_write_failed");
	if (m_engine->checkpoint.tick && !m_practice->enabled && !m_spectator->quiet)
	{
		const auto hash_definition = pbd::json::object_writer{}
		                                 .integer("version", 4)
		                                 .string("id", "combat-v4-p8c0-libc140")
		                                 .boolean("session", m_engine->session.enabled)
		                                 .boolean("round_lifecycle", m_engine->round_lifecycle)
		                                 .text();
		const auto tick_header = pbd::json::object_writer{}
		                             .string("type", "header")
		                             .integer("schema", 1)
		                             .string("source", "tick_boundary")
		                             .string("game_id", pbd::supported_game::title_id)
		                             .string("unit", "battle_update_call")
		                             .integer("update_entry_pc", pbd::supported_game::battle_update)
		                             .integer("update_return_pc", pbd::supported_game::battle_update_return)
		                             .integer("boundary_pc", boundary_pc)
		                             .integer_array("witness_addresses", battle_counter_addresses)
		                             .integer("emulation_generation", m_engine->generation)
		                             .string("combat_hash", "combat-v4-p8c0-libc140")
		                             .value("hash_definition", hash_definition)
		                             .line();
		const bool written = m_engine->checkpoint.tick_file.write(tick_header.data(), tick_header.size()) == tick_header.size();
		require(written || m_engine->optional_trace(), "tick_header_write_failed");
	}
}

void pbd::rollback_session::initialize_pacing()
{
	m_engine->pacing.credits.store(0);
	m_engine->pacing.armed.store(m_playback->replay.vblank ? 1u : 0u);
	m_engine->pacing.slew_us.store(0);
	m_engine->pacing.markers_missed.store(0);
	// A held replay keeps exact timing for rewind until it binds to a live set.
	const bool watching = m_spectator->channel || (m_spectator->standby && !m_playback->replay.takeover_fast);
	m_engine->pacing.exact.store(!watching && m_engine->correction.frames == replayed_frames::withheld ? 1u : 0u);
}

// What the connection line calls this run.
static u32 stats_mode(bool session, bool practice, bool peer, u32 ledger_delay)
{
	if (practice)
		return pbd::live_stats::mode_practice;
	if (peer)
		return session ? pbd::live_stats::mode_session : pbd::live_stats::mode_peer;
	return ledger_delay ? pbd::live_stats::mode_rolling : pbd::live_stats::mode_straight;
}

void pbd::rollback_session::start_session_workers(const std::array<ppu_intrp_func_t, 4>& originals)
{
	pbd_session_log.notice("Preparing input history for %u guarded updates; continuous peers retain a rolling window.",
		m_engine->rows.extent());
	prepare_undo_capture(utils::get_page_size());
	for (u32 index = 0; index < originals.size(); index++)
		m_originals[index].store(originals[index]);
	initialize_pacing();
	m_engine->live_stats = pbd::live_stats::publishing(m_playback->replay.controls);
	if (m_engine->live_stats)
	{
		const u32 ledger_delay = diagnostic_hooks::ledger_delay(*m_engine);
		m_engine->live_pub.configure({stats_mode(m_engine->session.enabled, m_practice->enabled, m_match->peer.enabled, ledger_delay),
			m_match->peer.enabled ? m_match->peer.delay.input_delay : ledger_delay,
			m_match->peer.enabled && m_match->peer.link.route == pbd::peer_endpoint::route::relay});
	}
	m_engine->active.store(true);
	m_engine->writer = pbd::launcher_files::start_workers([this]
		{
			return std::thread(&rollback_session::write_records, this);
		});
#if defined(_WIN32) || defined(__linux__)
	session_runtime::start_peer_receiver(m_engine->checkpoint, m_engine->session, m_match->peer);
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
		if (!m_header_attempted)
			write_header();
		if (m_header_written && !writer_started)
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
		configure_tick_session();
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
			m_engine->setup_failure = error.code;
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
