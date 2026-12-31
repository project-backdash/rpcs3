#pragma once

// The rollback machinery of one run: its input sequence, per-tick history, checkpoints, corrections, records and the
// session's shared index space. Every mode reaches it; each mode's own state lives with that mode.

#include "Emu/PBD/core/display/pbd_live_stats_publisher.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Emu/PBD/core/rollback/pbd_correction_window.h"
#include "Emu/PBD/core/rollback/pbd_update_script.h"
#include "Emu/PBD/core/session/pbd_diagnostic_slot.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_match_summary.h"
#include "Emu/PBD/core/session/pbd_session_policy.h"
#include "Emu/PBD/core/session/pbd_session_start.h"
#include "Emu/PBD/core/session/pbd_session_trace.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/core/util/pbd_host.h"
#include "Emu/PBD/core/util/pbd_host_timing.h"
#include "Emu/PBD/emulator/display/pbd_game_overlay_state.h"
#include "Emu/PBD/emulator/rollback/pbd_battle_clock.h"
#include "Emu/PBD/emulator/rollback/pbd_callback_presence.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_capture.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_memory.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_restore.h"
#include "Emu/PBD/emulator/rollback/pbd_correction_state.h"
#include "Emu/PBD/emulator/diagnostics/pbd_diagnostic_session.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_history.h"
#include "Emu/PBD/emulator/rollback/pbd_write_capture.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/session/pbd_match_summary_file.h"
#include "Emu/PBD/emulator/session/pbd_session_state.h"
#include "Emu/PBD/emulator/session/pbd_sound_options.h"

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace pbd::session_runtime
{
	struct peer_state;

	// The static-page checkpoints, the tick trace and its probe.
	struct checkpoint_state
	{
		// Tick boundary records live in their own file.
		bool tick = false;
		pbd::diagnostic_output tick_file;
		checkpoint_pages pages; // None when the run keeps no checkpoints.
		std::filesystem::path capture_directory;
		checkpoint_memory_writer memory;
		u32 exclusion_file_ranges = 0;
		bool unreadable_named = false; // The log has named the pages a capture could not read.
		// Checkpoint ring: one entry per boundary, slot index % ring.size(). A restore to m writes each page back once, from
		// the earliest of the entries m..T-1 that kept a copy (undo_restore::plan).
		std::vector<ring_entry> ring;
	};

	struct rollback_engine
	{
		// The switches as this boot began.
		const pbd::configuration::environment& configuration;
		const pbd::session_policy::description launch;

		// Raw traces do not feed the game. A finite verification run still requires its output.
		bool optional_trace() const noexcept
		{
			const auto& mode = configuration.launch();
			return launch.direct() || mode.spectator || mode.replay_game;
		}
		// The renderer's catch-up pacing, taken when the session is configured.
		pbd::replay_pacing::channel& pacing;
		rollback_engine(pbd::replay_pacing::channel& renderer_pacing, const pbd::configuration::environment& settings)
			: configuration(settings), launch(pbd::session_policy::read([this](const char* name)
										   {
											   return configuration.find(name);
										   })),
			  pacing(renderer_pacing)
		{
		}
		// Raised when configure() succeeds; the run's first end lowers it, and no callback runs the session after that.
		std::atomic<bool> active{false};
		tick_rows rows;
		std::atomic<u32> written_through{0}; // The record writer is done with the rows below it.
		std::unique_ptr<pbd::session_runtime::trace_buffer> trace;
		bool trace_missing = false;

		// A rolling session never lends history to the writer, even if there is no space for copies.
		void prepare_trace(bool quiet_spectator = false) noexcept
		{
			if (quiet_spectator)
				rows.quiet_spectator = true;
			else if (!trace && !trace_missing)
			{
				trace.reset(new (std::nothrow) trace_buffer);
				trace_missing = !trace;
			}
		}
		bool detached_trace() const noexcept
		{
			return trace || trace_missing || rows.quiet_watch();
		}

		callback_presence callback;
		pbd::diagnostic_slot<pbd::session_runtime::boundary_diagnostic> boundary_slot; // The newest boundary, for the freeze probe.
		u64 diagnostic_sequence = 0;
		pbd::match_summary::counter match_summary;
		pbd::session_trace::buffer<std::string, 64> pending_summaries;
		pbd::match_summary::append_file match_summary_file;
		void drain_match_summaries(const peer_state* ending = nullptr) noexcept;
		std::atomic<u32> reason{collecting};
		std::atomic<const char*> guard_failure{nullptr}; // Static guard name, published before the reason.
		// Local diagnostics for checks that must retain the launcher's general guard_failed classification.
		std::atomic<const char*> guard_detail{nullptr};
		// The main thread owns these until the run has ended and that thread has left the callback.
		bool update_active = false;
		u32 stage = 0;
		tick_carry carried;
		pbd::diagnostic_output file;
		std::thread writer;
		session_clock::time_point origin;
		u64 generation = 0;
		pbd::sound_options::runtime_application sound_options;
		std::filesystem::path status_directory;
		const char* setup_failure = nullptr;
		std::string input_script_sha256;
		// Execution index for the next input update.
		u32 next_index = 0;
		// The game's input ring as this PC last read it, per port (read_input_ring): the entry sample's port in a peer session,
		// each live port in Practice. A tap the input thread wrote into a slot overtaken before the read is kept, not lost.
		std::array<pbd::input_taps::ring_reader, 2> input_rings{};
		// PBD_STOP_FILE: the player asks for a graceful end; checked every 16 completed rows, and in the waits for the other PC.
		pbd::stop_request::session_file stop_file;
		// Play began past every standby: from then on the boot watch never answers STOP for this game.
		bool stop_handed_over = false;
		// PBD_ROUND_TRANSITIONS=1, to observe: a test run inside one round goes on past its end, takes the counters as the
		// game sets them there and records what would end it otherwise.
		bool round_transitions = false;
		// PBD_ROUND_LIFECYCLE=1 keeps network frame identities monotone across game-counter resets.
		// Fight/non-fight checks and accepted scene pairs: docs/pbd-session-contract.md, "One step of a session".
		bool round_lifecycle = false;
		// Owner-side publisher of the stats block the status line and a replay viewer read. live_stats is decided when the
		// session starts (pbd::live_stats::publishing); false = nothing is ever written to the block.
		bool live_stats = false;
		pbd::live_stats::publisher live_pub;
		pbd::live_stats::publisher* shown_stats() noexcept
		{
			return live_stats ? &live_pub : nullptr;
		}
		checkpoint_state checkpoint;
		pbd::rollback::repeated_tick reexecution;
		correction_state correction;
		// What this game's first frames must show: the arcade start, unless the launch names another or a session reads its own.
		initial_state_expectations start;
		battle_clock_state battle_clock;

		// The skipped coordinates never ran here. Compare counters with the last real tick
		// and advance guest time by just one frame, on both the player and the watching PC.
		void align_boundary(u32 target)
		{
			if (target <= next_index)
				return;
			if (next_index)
				rows.claim_tick(target - 1) = rows.tick_at(next_index - 1);
			battle_clock.renumber(next_index, target);
			carried.consumer_offset = pbd::session_start::counter_offset(static_cast<u32>(carried.consumer_offset), 0, target - next_index);
			next_index = target;
		}

		write_capture writes;                                              // The pages that each tick writes.
		pbd::host_timing::state host_timing{.enabled = pbd::host::wine()}; // host_timing rows, under Wine only
		session_state session;
		pbd::direct_match direct_match;
		bool direct_match_end_pending = false;
		game_overlay_state game_overlay;
		pbd::throw_break::session_state throw_break;
#ifdef PBD_DIAGNOSTIC_BUILD
		pbd::session_runtime::diagnostic_state diagnostic;
#endif
		checkpoint_restore_target restore_target() noexcept
		{
			checkpoint_restore_target target{checkpoint.memory, checkpoint.pages.addresses(), pacing.restores_started, static_cast<bool>(correction.file)};
#ifdef PBD_DIAGNOSTIC_BUILD
			if (diagnostic.restore_suspend)
				target.suspend = diagnostic_hooks::restore_suspended;
#endif
			return target;
		}

		// Nanoseconds since origin on the session clock.
		u64 now_ns() const noexcept
		{
			return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - origin).count());
		}
		// The session callback's exit.
		void end_callback() noexcept
		{
			boundary_slot.publish({generation, ++diagnostic_sequence, next_index, correction.window.at(), correction.window.depth(), reexecution.active(),
				session.segments.number, session.segments.index, session.matches, session.gate.seg, session.gate.ready, session.gate.through,
				session.in_match, session.gate.opened});
			callback.leave(now_ns());
		}
		// An exit before the tick is dispatched: lets the record writer finish, but publishes no boundary, and the freeze
		// probe goes on counting from the callback's entry.
		void release_callback() noexcept
		{
			callback.release();
		}
	};

	// Frame within the current match (0 outside one), counted from its first battle-scene boundary: the coordinate a replay's
	// moments are named by, identical in the recording and in every replay of it.
	inline u32 match_frame(const rollback_engine& engine, u32 index)
	{
		if (engine.direct_match.enabled() && !engine.direct_match.live_inputs() && engine.direct_match.begun())
			return engine.direct_match.recorded_frame(index);
		return engine.session.in_match && index > engine.session.match_start ? index - engine.session.match_start : 0;
	}
} // namespace pbd::session_runtime
