#pragma once

// The rollback machinery of one run: its input sequence, per-tick history, checkpoints, corrections, records and the
// session's shared index space. Every mode reaches it; each mode's own state lives with that mode.

#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "pbd_rollback_session_common.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_session_policy.h"
#include "Emu/PBD/core/session/pbd_diagnostic_slot.h"
#include "Emu/PBD/core/session/pbd_mismatch_bundle.h"
#include "Emu/PBD/core/rollback/pbd_undo_restore.h"
#include "Emu/PBD/core/rollback/pbd_correction_journal.h"
#include "Emu/PBD/core/util/pbd_host.h"
#include "Emu/PBD/core/util/pbd_host_timing.h"
#include "pbd_diagnostic_session.h"
#include "Emu/PBD/core/session/pbd_match_summary.h"
#include "Emu/PBD/emulator/session/pbd_match_summary_file.h"

namespace pbd::session_runtime
{
	// Only the boundary owner publishes these facts; the writer reads this snapshot without walking owner history.
	struct boundary_diagnostic
	{
		u64 generation = 0, sequence = 0;
		u32 next_index = 0, correction_at = 0, correction_depth = 0;
		bool reexecution_active = false;
		u32 segment = 0, segment_index = 0, matches = 0;
		u32 gate_segment = 0, ready = 0, through = 0;
		bool in_match = false, gate_open = false;
	};

	struct practice_prefix
	{
		u64 completed = 0, injected = 0;
	};
	struct practice_anchor_metadata
	{
		bool valid = false;
		tick_sample tick{};
		u8 match = 0, neutral = 0, start = 0;
		practice_prefix prefix{};
	};
	// Per-tick records, resized together and reached through history_slot().
	struct history_state
	{
		pbd::session_history::buffer<update_sample, rollback_session::max_updates> samples{0};
		bool practice_continuous = false;
		bool session_continuous = false, session_history_rolling = false;
		pbd::practice::rolling::window<2048> practice_window;
		practice_prefix practice_produced{}, practice_rewind_prefix{};
		practice_anchor_metadata practice_anchor{};
		pbd::session_history::buffer<tick_sample, rollback_session::max_updates> ticks{0};
		pbd::session_history::buffer<u8, rollback_session::max_updates> entry_assigned{};
		pbd::session_history::buffer<u16, rollback_session::max_updates> live_inputs{}; // Live controller: the owned port input fixed at each tick's first dispatch.
		pbd::session_history::buffer<u16, rollback_session::max_updates> entry_sample{};
		pbd::session_history::buffer<u8, rollback_session::max_updates> entry_sampled{};
		pbd::session_history::buffer<u8, rollback_session::max_updates> live_fixed{};
		pbd::session_history::buffer<u16, rollback_session::max_updates> peer_remote_value{};
		pbd::session_history::buffer<s32, rollback_session::max_updates> peer_remote_arrival{}; // Local boundary index at first receipt; -1 = not received.
		pbd::session_history::buffer<u8, rollback_session::max_updates> session_start_suppressed{};
		pbd::session_history::buffer<u8, rollback_session::max_updates> session_start_masked_at{}, session_start_executed_at{};
		pbd::session_history::buffer<u8, rollback_session::max_updates> match_ticks{}; // 1 = battle-scene boundary (session mode), set at the first dispatch of the tick
		// Session neutral input: loading scenes take a variable number of frames per host, so the game gets 0 on both
		// ports there while the row keeps the published value.
		pbd::session_history::buffer<u8, rollback_session::max_updates> input_neutral_ticks{};
		pbd::session_history::buffer<pbd::match_recording::observation, rollback_session::max_updates> match_replay_observations{0};
		pbd::session_history::buffer<u8, rollback_session::max_updates> match_replay_observed{0};
		pbd::session_history::buffer<u8, rollback_session::max_updates> lockstep_ticks{}; // 1 = tick dispatched in phase lockstep (received remote value is usable at once).

		usz slot(u32 index) const noexcept
		{
			return practice_continuous ? practice_window.slot(index) : index;
		}

		// Every per-tick record grows together, to the session's extent; the replay observations only when a match is
		// recorded.
		void extend(u32 extent, bool match_observations, bool retain_all = false)
		{
			samples.resize(extent, retain_all);
			ticks.resize(extent, retain_all);
			entry_assigned.resize(extent, retain_all);
			live_inputs.resize(extent, retain_all);
			entry_sample.resize(extent, retain_all);
			entry_sampled.resize(extent, retain_all);
			live_fixed.resize(extent, retain_all);
			peer_remote_value.resize(extent, retain_all);
			peer_remote_arrival.resize(extent, retain_all);
			session_start_suppressed.resize(extent, retain_all);
			session_start_masked_at.resize(extent, retain_all);
			session_start_executed_at.resize(extent, retain_all);
			match_ticks.resize(extent, retain_all);
			input_neutral_ticks.resize(extent, retain_all);
			lockstep_ticks.resize(extent, retain_all);
			if (match_observations)
			{
				match_replay_observations.resize(extent, retain_all);
				match_replay_observed.resize(extent, retain_all);
			}
		}

		u32 extent(const std::vector<pbd::update_inputs>& inputs) const noexcept
		{
			// The guest counter and wire identities are signed 32-bit values.
			return session_continuous ? 0x7fff0000u : static_cast<u32>(inputs.size());
		}

		bool contains(u32 index, const std::vector<pbd::update_inputs>& inputs, const std::atomic<u32>& published) const noexcept
		{
			if (practice_continuous)
				return practice_window.owns(index);
			return index < extent(inputs) && (!session_history_rolling ||
												 pbd::session_history::buffer<u8, rollback_session::max_updates>::retained(index, published.load(std::memory_order_acquire)));
		}
	};
	// The static-page checkpoints, the tick trace and its probe.
	struct checkpoint_state
	{
		// Tick boundary records live in their own file.
		bool tick = false;
		u32 tick_hold_index = 0, tick_hold_ms = 100;
		pbd::diagnostic_output tick_file;
		bool capture_tick_state = false;
		std::vector<u32> checkpoint_pages;
		// Address-contiguous runs of checkpoint pages; each run is one stream copy with non-temporal stores, so capture
		// does not evict the game's data.
		std::vector<std::pair<u32, u32>> checkpoint_runs;
		std::unique_ptr<copy_pool> capture_pool; // PBD_TICK_CAPTURE_THREADS helpers; none = copy on the owner thread only
		// Per-tick effect-region hashes for comparing runs; on without a peer, off with one; PBD_TICK_EFFECT_HASH
		// overrides.
		int effect_hash = -1;
		std::filesystem::path capture_directory;
		checkpoint_memory_writer memory;
		u32 exclusion_file_ranges = 0;
		// Capture the tick write set and owner context at one later boundary for cross-run comparison.
		u32 late_index = 0;
		std::vector<u32> dump_indices; // PBD_TICK_DUMP_INDEX (diagnostic builds): guest-memory snapshots at these boundaries.
		// Checkpoint ring: one entry per boundary, slot index % ring.size(). A restore to m applies the undo pages of
		// entries T-1..m newest to oldest.
		std::vector<ring_entry> ring;
	};
	// Owner-thread execution cursor for a restored tick.
	struct reexecution_state
	{
		bool active = false;
		u32 index = 0;
	};
	// Which restores re-read the restored pages and compare them with the checkpoint: a peer session checks none unless the
	// launcher asks for the first four; every other correction checks each one.
	enum class restore_check : u8
	{
		every,
		first_four,
		none,
	};

	// In-place corrections: their window, clock replay, restore costs and readback.
	struct correction_state
	{
		u64 undo_excluded = 0; // undo bytes skipped by the declared exclusions in this correction
		// Restore the corrected tick's frame-start timestamp so load monitoring uses its logical time.
		// See docs/design/netcode-restore-clock.md.
		bool frame_start_adapted = false;
		bool active = false;
		u32 peer_held_index = 0xffffffffu; // Latest boundary whose entry held for the other peer (diagnostics for late restarts).
		u32 at = 0, depth = 0, phase = 0;
		u64 restore_ns = 0, written = 0;
		pbd::undo_restore::plan undo_restore_plan;
		// Correction budget: the phases inside restore_ns. In peer sessions the confirmed-state hashes are the running check.
		u64 rewind_ns = 0, rearm_ns = 0;
		pbd::correction_journal::sink<> file;
		// The owner thread formats each journal row here and the journal copies it out, so a row allocates only when it
		// outgrows every earlier one.
		std::string row_text;
		// Creates tick-correction.jsonl (never over an existing one) and starts its writer.
		bool open_journal(const std::filesystem::path& directory)
		{
			const auto path = (directory / "tick-correction.jsonl").u8string();
			if (!file.open(std::string(path.begin(), path.end())))
				return false;
			row_text.reserve(16 * 1024);
			file.start(pbd::diagnostics::cancel_write);
			return true;
		}
		// Exact withhold (see pbd_replay_pacing.h): correction.withhold_flagged counts the re-executed frames the published markers name.
		bool withhold_exact = false;
		u32 withhold_flagged = 0;
		// Diagnostic builds: restore under suspend-all, so no SPU job reads memory mid-rewind. The RSX thread keeps
		// running.
		bool restore_suspend = false;
		bool replay_skip_draws = false;        // PBD_REPLAY_SKIP_DRAWS=1: replayed frames are flipped without their draw calls
		u64 suspend_ns = 0;                    // wall time of the suspended restore (0 when not suspended)
		const char* suspend_skipped = nullptr; // why a requested suspension was not used for this correction
		u64 undo_applied = 0;
		// The latest correction's undone, kept and foreign pages, formatted only into its journal row.
		std::vector<std::array<u32, 4>> undo_pages;
		std::vector<std::array<u32, 3>> skip_pages;
		std::vector<std::array<u32, 2>> foreign_pages;
		session_clock::time_point begin{}; // Restore start of the latest correction (for correction_wall_ns).
		u64 audio_begin[3]{};              // cellAudio underruns / time advances / silence blocks at the restore start (cumulative).
		bool all_known = false;            // The running correction was triggered at a phase-lockstep boundary: every window tick is known.
		// Clock recording and replay inside a correction window.
		struct clock_state
		{
			bool error = false, recording = false;
			u32 tick = 0, cursor = 0, mismatches = 0;
			// Replay follows boundary-to-boundary intervals, exactly like recording (switched at input entries, not at row completion).
			bool replaying = false;
			u32 replay_tick = 0;
			std::array<u32, 8> replay_counts{}, journal_sizes{};
		} clock;
		// The guest locks a restore waits for.
		struct locks_state
		{
			bool free = false;
			u64 wait_ns = 0;                    // Time spent waiting for the guest locks before the latest ledger or peer restore.
			std::string busy, forced_signature; // Busy locks at the latest restore; the set last forced
			bool forced = false;
		} locks;
		// The readback that verifies a restore.
		struct readback_state
		{
			bool ok = false;
			u64 diff = 0, excluded = 0;
			u64 ns = 0;
			restore_check check = restore_check::every;
			bool checked = false;
			std::string spans; // Non-excluded bytes that differed right after the restore write.
		} readback;
		struct window_state
		{
			// Time spent inside the session's callback during a correction window (from the restore start), so that a
			// window's wall time splits into restore, session work and guest execution. Per callback address: [pc, ns, calls].
			session_clock::time_point scope_start{};
			u64 hook_ns = 0;
			bool open = false;
			std::array<std::array<u64, 3>, 8> hook_by_pc{};
		} window;
		// Black-flash diagnostics: the renderer at a restore and at the window's end.
		struct render_state
		{
			// Black-flash diagnostics: PBD_RESTORE_RENDER_WAIT_MS waits up to N ms for the renderer to consume work
			// submitted before the restore.
			u32 wait_ms = 0;
			u64 wait_ns = 0;
			bool wait_ok = false, waited = false;
			u64 rsx_ended = 0, rsx_skipped = 0, restore_steady_ns = 0;
			u32 rsx_parked = 0, rsx_get = 0, rsx_put = 0, marker_slot = 0;
			bool marker_published = false;
			// An idle FIFO (GET == PUT) sampled by the wait while other threads still run is not an owned safe point (only the
			// parked frame handshake is): the rewind re-checks it right before its first write and counts a stale sample.
			bool safe_point_stale = false;
			u32 safe_point_stale_total = 0;
		} render;
	};
	// The battle clock (PBD_BATTLE_CLOCK): guest time from battle progress.
	struct battle_clock_state
	{
		// Battle clock (PBD_BATTLE_CLOCK=1): main-PPU timebase reads return the restored anchor plus one sixtieth of a
		// second per tick, fixed at tick start; re-executed ticks derive time from their index.
		bool enabled = false;
		u64 anchor = 0, freq = 0, reads = 0;
		s64 tick = -1;
		// The session configures during module loading, before Emulator::FixGuestTime restores the savestate timebase, so the
		// anchor is taken on first use; a policy read before a valid anchor fails the run closed at the next boundary.
		bool anchor_set = false, early_read = false;
		// PBD_BATTLE_CLOCK=2 aligns the step to the frame-start timestamp sample, cleared at every boundary, so it
		// needs no checkpoint and never decreases.
		u32 version = 0;
		bool frame_started = false, site_checked = false;
		u64 frame_samples = 0;
	};
	// Undo pages: the first write of each page in a tick, captured from its write fault into that tick's ring entry.
	struct undo_state
	{
		void reset_journal(ring_entry& entry);
		u32 tick = 0, max_pages = 0;
		bool ready = false;
		u64 saves = 0, overflows = 0;
		std::vector<std::pair<u64, u64>> deny; // Spans never armed: the compiled deny list, or a diagnostic PBD_TICK_UNDO_DENY.
		// PBD_TICK_UNDO_ADMIT_IO_SPANS = hex "lo-hi,lo-hi" (end exclusive): RSX-IO mapped heap inside these spans IS armed
		// although the rest of the IO map is refused; arming the whole heap freezes the game.
		std::vector<std::pair<u64, u64>> armed_io_spans;
		bool admit_rsx_io = false; // A diagnostic build's PBD_TICK_UNDO_ADMIT arms every RSX-IO page.
	};
	// Write-fault capture, the one undo capture: see the design notes above fault_protect.
	struct fault_state
	{
		bool armed_all = false, capture_foreign = false;
		std::atomic<u64> lock{0};        // Host thread tag holding the capture lock.
		std::vector<u64> never_arm_bits; // Pages never write-protected: static set, RSX-facing, deny spans.
		// Other threads' stacks are never armed: their first writes are never captured, so arming would only cost
		// faults and re-protect calls.
		u32 owner_stack_lo = 0, owner_stack_hi = 0;
		bool foreign_stack(u64 page) const noexcept
		{
			return owner_stack_hi && page >= 0xD0000000ull && !(page >= owner_stack_lo && page < owner_stack_hi);
		}
		// Pages whose first write in a tick came from another thread; they stay uncaptured that tick, so the owner's
		// later stores there are not rewound.
		std::vector<u64> foreign_page_bits;
		std::vector<u32> disarmed;    // Pages unprotected since the last boundary re-arm.
		std::vector<std::string> log; // Diagnostic rows produced under the capture lock, drained by the owner at a boundary.
		u64 captures = 0, foreign = 0, foreign_pages = 0, events = 0, events_mark = 0, capture_ns = 0, capture_ns_mark = 0;
		u64 armed_pages = 0, arm_calls = 0, arm_ns = 0, remaps = 0;
	};
	// Retain combat-region bytes by tick so a mismatch can include the failing run's state.
	// See docs/design/session-input-records.md.
	struct region_slot
	{
		u32 tag = 0;
		std::array<u8, 0x11a0> r0{};
		std::array<u8, 0xc54> r1{};
		std::array<u8, 0x80> r2{};
		pbd::mismatch_bundle::transition witness{};
	};
	// A bundle and its stop marker fit the run's mismatch reserve, which no trace can spend.
	static_assert(8 + 4 + 17 * (4 + sizeof(region_slot::r0) + sizeof(region_slot::r1) + sizeof(region_slot::r2) + sizeof(region_slot::witness)) + 128 <=
				  pbd::diagnostics::mismatch_reserve);
	// Session mode: menus and matches in one index space, segments, start policy and leaving.
	struct session_state
	{
		// Menus use lockstep in the session's shared index space; leaving battle ends only the match.
		// See docs/design/netcode-segment-barrier.md.
		bool enabled = false;
		bool in_match = false;
		// Session input policy.
		bool mask_start = false, failstop = false;
		u64 start_masked = 0, start_in_battle_executed = 0;
		// Start reaches only native intro and win-screen dispatches; a withheld press stays withheld until release.
		bool start_skip = false;
		u64 start_fight_masked = 0, start_passed = 0;
		std::atomic<bool> end_sent{false};
		// The leave chord's consecutive accepted samples and the next index that may count, so a sample is never
		// counted twice.
		u32 leave_hold = 0, leave_next_source = 0;
		bool leave_start_held = false; // Start stays removed after the combination until it is released
		u64 selects_masked = 0;
		// An end asked for between rows (the leave hold, leaving VS mode), taken at the next completed row like the stop file.
		u32 pending_end = 0; // finish_reason; collecting = none
		// First boundary of the current run of scene-0 boundaries (session_left_vs_boundaries), ~0u outside one.
		u32 scene0_since = ~0u;
		u32 matches = 0, match_start = 0;
		u32 menu_hash_mask = 0; // PBD_SESSION_MENU_HASH: combat regions (bit k = region k) enforced on MENU ticks; match ticks: all three
		u32 seed = 0;
		bool seed_set = false;
		u32 generator_syncs = 0;
		bool start_synced = false; // the session's first frame: counter and generator set from the session seed (see the barrier block)
		// Set both random-panel words from the session seed before character selection advances.
		// See docs/design/netcode-segment-barrier.md.
		u32 random_panel_syncs = 0;
		std::vector<region_slot> region_ring;
		bool mismatch_bundle_written = false;
		pbd::mismatch_bundle::result mismatch_bundle_result;
		// Diagnostic builds only: guest memory snapshots at each match's first frame.
		bool dump_matches = false;
		std::vector<std::pair<u64, u64>> snapshot_ranges;
		// Segments: the barrier's scenes, indices and counters, this PC's and the other's.
		struct segments_state
		{
			// Align a new segment at the larger announced index before either peer executes it.
			// See docs/design/netcode-segment-barrier.md.
			u32 number = 0, index = 0, scene = 0;
			std::array<u32, 2> last_scene{};
			bool last_scene_valid = false;
			u32 peer_newest = 0;                                          // newest segment the other peer has announced
			std::array<u32, 8> peer_number{}, peer_index{}, peer_scene{}; // by segment % 8 (current and previous per datagram)
			u32 prev_index = 0, prev_scene = 0;
			// Keep the frame counter monotone on both peers and reseed the generator on menu entry.
			// See docs/design/netcode-segment-barrier.md.
			u32 counter = 0, prev_counter = 0;
			std::array<u32, 8> peer_counter{};
			// Local stakes at the current/previous segment start, and peer stakes by segment % 8. Commands plan only from
			// matching words at the same barrier, since the launchers can deliver their stakes at different times.
			u32 rank_stakes = 0, prev_rank_stakes = 0;
			std::array<u32, 8> peer_rank_stakes{};
			// The same for the PLAYER DATA numbers each PC would write at the barrier: the bars
			// change only to numbers both announced.
			u32 records = 0, prev_records = 0;
			std::array<u32, 8> peer_records{};
			u32 look_slot = 0, prev_look_slot = 0;
			std::array<u32, 8> peer_look_slot{};
		} segments;
		// The exit gate and the settle hold of the pre-battle screens.
		struct gate_state
		{
			u32 settle_ms = 0, settle_scene = 12; // see the settle hold in the barrier block (off by default: it does not equalise scene 12)
			// Hold the final readiness check until both peers can leave the loading screen together.
			// See docs/design/netcode-session-digests.md.
			bool enabled = false;
			u32 lag = 8, seg = 0, ready = 0; // gated segment, first ready index + 1 (0 = not yet)
			u32 through = 0;                 // readiness tests of every index below this value are recorded (sent to the other peer)
			bool opened = false;
			// Since when this PC, ready, has held the screen for the other one: the bound on that hold. Host time, never
			// sent, saved or read by the game.
			bool waiting = false;
			session_clock::time_point waiting_from{};
			u64 waiting_credit = 0;
			std::array<u32, 8> peer_ready_seg{}, peer_ready{}, peer_through_seg{}, peer_through{}; // other peer's, by segment % 8
		} gate;
		// The stage, segment and options digests both peers exchange, and the button maps.
		struct digests_state
		{
			// Compare stage-controller parameters at match start, before their effects can diverge.
			// See docs/design/netcode-session-digests.md.
			u32 stage_match = 0, stage = 0, stage_count = 0;
			std::array<u32, 8> peer_stage_match{}, peer_stage{};
			// Compare synchronized menu state at every segment and save/player records at session start.
			// See docs/design/netcode-session-digests.md.
			u32 segment_seg = 0, segment = 0;
			std::array<u32, 8> peer_segment_seg{}, peer_segment{};
			// Compare VS options at session and match start; install each peer's map for its own port.
			// See docs/design/netcode-session-digests.md.
			bool enabled = true; // PBD_SESSION_OPTIONS=0 turns the digests and the map exchange off
			u32 options_seq = 0, options = 0;
			std::array<u32, 8> peer_options_seq{}, peer_options{};
			std::array<u8, 32> own_map{}, peer_map{};
			bool own_map_valid = false, peer_map_valid = false, maps_installed = false;
		} digests;
	};
	// The launcher-to-game menu channel.
	struct game_overlay_state
	{
		// The launcher-to-game menu channel, mutated only by the owner; the RSX thread gets a published copy. A claimed
		// controller stays neutral until released.
		bool enabled = false, claim = false, ignore_until_release = false, audio_muted = false;
		std::filesystem::path dir, command;
		pbd::game_overlay::snapshot panel{};
		// The selected= of the newest launcher file, which may differ from the panel's highlight once the player moved it
		//.
		u32 file_selected = 0;
		session_clock::time_point next_poll{};
		// Write time of the newest command file that parsed; an unchanged file is not opened again (see poll_command).
		std::filesystem::file_time_type read_written{};
		bool read_valid = false;
		u64 event_serial = 0;
		u16 pad_prev = 0;
		// Buttons the claim saw down that this PC's accepted samples have not yet shown released (pbd::game_overlay::hold_buttons,
		// accept_local_sample). Read only where a peer session accepts local input.
		u16 hold_buttons = 0;
		std::string last_error;
		// search.pbd beside menu.pbd: the matchmaking search badge.
		pbd::search_badge::reader search{};
	};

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
		// The input script's first index; a diagnostic build may resume a capture from a later one.
		u32 start_index = 0;
		std::vector<pbd::update_inputs> input_sequence;
		std::atomic<u32> published{0};
		std::atomic<u32> written_through{0};
		std::unique_ptr<pbd::session_runtime::trace_buffer> trace;
		std::atomic<bool> in_callback{false};
		std::atomic<u64> last_callback_ns{0};                                          // Freeze probe: time (since origin) of the newest session callback
		std::atomic<u64> overlay_poll_ns{0};                                           // Newest completed menu poll while a boundary is deliberately held
		pbd::diagnostic_slot<pbd::session_runtime::boundary_diagnostic> boundary_slot; // The newest boundary, for the freeze probe.
		u64 diagnostic_sequence = 0;
		u64 callback_ns = 0; // Owner copy of the health stamp; no second clock read for match timing.
		pbd::match_summary::counter match_summary;
		pbd::foreign_writes::counter foreign_writes;
		pbd::match_summary::append_file match_summary_file;
		std::atomic<u32> reason{collecting};
		std::atomic<const char*> guard_failure{nullptr}; // Static guard name, published before the terminal reason.
		// Single selected PPU owns these until the active/in_callback drain barrier.
		bool update_active = false;
		u32 stage = 0;
		std::array<u32, 2> previous_held{};
		pbd::diagnostic_output file;
		std::thread writer;
		session_clock::time_point origin;
		u64 generation = 0;
		pbd::sound_options::runtime_application sound_options;
		bool initial_validation_passed = false;
		std::filesystem::path status_directory;
		std::optional<bool> checkpoint_usable;
		bool header_attempted = false;
		bool header_written = false;
		const char* setup_failure = nullptr;
		std::string input_script_sha256;
		// Execution index for the next input update. published only advances over confirmed rows, so a
		// correction window stays unpublished until it is re-executed with authoritative inputs.
		u32 next_index = 0;
		// The game's input ring as this PC last read it, per port (read_input_ring): the entry sample's port in a peer session,
		// each live port in Practice. A tap the input thread wrote into a slot overtaken before the read is kept, not lost.
		std::array<pbd::input_taps::ring_reader, 2> input_rings{};
		std::string stop_file; // PBD_STOP_FILE: the player asks for a graceful end; checked every 16 completed rows, and on the clock in the waits for the other PC.
		// Play began past every standby: from then on the boot watch never answers STOP for this game.
		bool stop_handed_over = false;
		// PBD_ROUND_TRANSITIONS=1 (observational): the one-round contract re-anchors at a battle counter reset and
		// records instead of failing.
		bool round_transitions = false;
		s32 consumer_offset = 0;
		// PBD_ROUND_LIFECYCLE=1 keeps network frame identities monotone across game-counter resets.
		// Fight/non-fight checks and accepted scene pairs are described in docs/pbd-session-contract.md.
		bool round_lifecycle = false;
		static constexpr u32 settle_distrust_caps = 3;
		static constexpr u32 practice_sides_rows = 6;
		// Corrections are confined to fights plus `delay` boundaries after the last; elsewhere boundaries run lockstep,
		// because outside fights the render thread drives a shared frame object a restore would rewind.
		u32 last_fight_index = 0;
		// Owner-side publisher of the stats block the connection line reads. live_stats is decided once per
		// process with PBD_NET_OVERLAY; false = nothing is ever written to the block.
		bool live_stats = false;
		pbd::live_stats::publisher live_pub;
		history_state history;
		checkpoint_state checkpoint;
		reexecution_state reexecution;
		correction_state correction;
		battle_clock_state battle_clock;
		undo_state undo;
		fault_state fault;
		pbd::host_timing::state host_timing{.enabled = pbd::host::wine()}; // host_timing rows, under Wine only
		session_state session;
		pbd_direct_match direct_match;
		bool direct_match_end_pending = false;
		game_overlay_state game_overlay;
		pbd::throw_break::session_state throw_break;
#ifdef PBD_DIAGNOSTIC_BUILD
		pbd::session_runtime::diagnostic_state diagnostic;
#endif
		usz history_slot(u32 index) const noexcept
		{
			return history.slot(index);
		}
		bool history_contains(u32 index) const noexcept
		{
			return history.contains(index, input_sequence, published);
		}
		update_sample& sample_at(u32 index) noexcept
		{
			return history.samples[history_slot(index)];
		}
		const update_sample& sample_at(u32 index) const noexcept
		{
			return history.samples[history_slot(index)];
		}
		tick_sample& tick_at(u32 index) noexcept
		{
			return history.ticks[history_slot(index)];
		}
		u8& match_at(u32 index) noexcept
		{
			return history.match_ticks[history_slot(index)];
		}
		const u8& match_at(u32 index) const noexcept
		{
			return history.match_ticks[history_slot(index)];
		}
		u8& neutral_at(u32 index) noexcept
		{
			return history.input_neutral_ticks[history_slot(index)];
		}
		u8& start_executed_at(u32 index) noexcept
		{
			return history.session_start_executed_at[history_slot(index)];
		}
		u32 extent() const noexcept
		{
			return history.extent(input_sequence);
		}
		pbd::update_inputs input_at(u32 index) const noexcept
		{
			return index < input_sequence.size() ? input_sequence[index] : pbd::update_inputs{};
		}
		// A watch lasts as long as the set it follows, so a watcher's session has no last update and its history rolls, as a
		// held game's does. A watcher never returns to an earlier row: each is final once published (history_retired).
		void roll_watch_history(bool match_observations)
		{
			history.session_continuous = history.session_history_rolling = true;
			history.extend(extent(), match_observations);
		}
		// Write-fault capture: write-protect pages so their first write is captured, or
		// give them their mapping's protection back. The capture lock is held by every caller but fault_protect's.
		void fault_protect(std::vector<u32>& pages, bool arm) noexcept;
		void fault_arm_all() noexcept;
		void fault_rearm() noexcept;
		void fault_disarm_all() noexcept;
		// Nanoseconds since origin on the session clock.
		u64 now_ns() const noexcept
		{
			return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - origin).count());
		}
		// The session callback's exit: the stamp first, because the freeze probe reads in_callback before last_callback_ns.
		void end_callback() noexcept
		{
			boundary_slot.publish({generation, ++diagnostic_sequence, next_index, correction.at, correction.depth, reexecution.active,
				session.segments.number, session.segments.index, session.matches, session.gate.seg, session.gate.ready, session.gate.through,
				session.in_match, session.gate.opened});
			last_callback_ns.store(static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - origin).count()) | 1, std::memory_order_relaxed);
			in_callback.store(false);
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
