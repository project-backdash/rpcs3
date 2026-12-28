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
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/core/util/pbd_host.h"
#include "Emu/PBD/core/util/pbd_host_timing.h"
#include "Emu/PBD/emulator/display/pbd_game_overlay_state.h"
#include "Emu/PBD/emulator/rollback/pbd_battle_clock.h"
#include "Emu/PBD/emulator/rollback/pbd_callback_presence.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_ring.h"
#include "Emu/PBD/emulator/rollback/pbd_correction_state.h"
#include "Emu/PBD/emulator/rollback/pbd_diagnostic_session.h"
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
#include <string>
#include <thread>
#include <vector>

namespace pbd::session_runtime
{
	struct rollback_engine
	{
		// The switches as this boot began.
		const pbd::configuration::environment& configuration;
		const pbd::session_policy::description launch;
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
		callback_presence callback;
		pbd::diagnostic_slot<pbd::session_runtime::boundary_diagnostic> boundary_slot; // The newest boundary, for the freeze probe.
		u64 diagnostic_sequence = 0;
		pbd::match_summary::counter match_summary;
		pbd::match_summary::append_file match_summary_file;
		std::atomic<u32> reason{collecting};
		std::atomic<const char*> guard_failure{nullptr}; // Static guard name, published before the reason.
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
