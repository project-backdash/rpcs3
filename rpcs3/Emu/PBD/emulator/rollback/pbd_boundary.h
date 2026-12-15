#pragma once

// One boundary call: the owner PPU at the game's frame boundary, the stage pc, the run's rollback engine and the state of
// each mode. Only the selected PPU makes one, and its references expire with the call.

#include "Emu/PBD/emulator/rollback/pbd_rollback_engine.h"
#include "Emu/PBD/emulator/peer/pbd_peer_match.h"
#include "Emu/PBD/emulator/replay/pbd_replay_playback.h"
#include "Emu/PBD/emulator/match/pbd_spectator_state.h"
#include "Emu/PBD/emulator/practice/pbd_practice_state.h"
#include <span>
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"
#include "Emu/PBD/emulator/practice/pbd_practice_memory.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"

namespace pbd::session_runtime
{
	inline bool stop_file_written(const std::string& file, session_clock::time_point& read_at)
	{
		if (file.empty())
			return false;
		const auto now = session_clock::now();
		if (now - read_at < std::chrono::milliseconds(50))
			return false;
		read_at = now;
		return fs::is_file(file);
	}

	// The end of a replay's fast forward: the vblank rate and the sound return to what they were.
	inline void end_replay_fast(rollback_engine& engine, replay_playback& playback, u32 index) noexcept
	{
		if (!playback.replay.fast.active)
			return;
		playback.replay.fast.active = false;
		playback.replay.fast.to_match = 0;
		playback.replay.fast.to_frame = 0;
		playback.replay.fast.until_match = 0;
		playback.takeover.next_round = 0;
		playback.takeover.next_match = 0;
		if (playback.replay.viewer_enabled)
			playback.replay.viewer.barrier(pbd_local_pad_word());
		g_cfg.video.vblank_rate.set(playback.replay.fast.saved_vblank);
		engine.pacing.vblank_request.store(static_cast<u32>(playback.replay.fast.saved_vblank), std::memory_order_release);
		pbd::player_volume::restore();
		pbd_session_log.warning("Replay: fast forward ends at boundary %u (match %u played); normal speed and sound.", index, engine.session.matches);
	}

	// Ends the run for `reason`; the first end stands. Host, writer and receiver threads may call it while the owner runs.
	void finish(rollback_engine& engine, peer_match& match, u32 reason) noexcept;

	// The parts of configure() a held game repeats at its bind, and the throw break rule's playback and round start.
	bool watcher_mode(const rollback_engine& engine, const peer_match& match, const replay_playback& playback, const practice_state& practice);
	pbd::spectator_standby::policy watcher_policy(const rollback_engine& engine);
	const char* accept_spectator(rollback_engine& engine, peer_match& match, replay_playback& playback, practice_state& practice,
		spectator_state& spectator, const std::filesystem::path& root, pbd::spectator::manifest&& manifest);
	const char* configure_throw_break_playback(rollback_engine& engine, const peer_match& match, const practice_state& practice,
		const spectator_state& spectator) noexcept;
	std::optional<pbd::throw_break::lookahead_setting> throw_break_round_start(const rollback_engine& engine, bool round) noexcept;
	void configure_lobby_channel(rollback_engine& engine, peer_match& match, replay_playback& playback, const practice_state& practice,
		const std::filesystem::path& root, bool late_bound = false);
	void configure_match_replay(rollback_engine& engine, replay_playback& playback);
	void configure_live_recording(rollback_engine& engine, peer_match& match, replay_playback& playback, const practice_state& practice);
	void start_peer_receiver(rollback_engine& engine, peer_match& match);
	void check_start_state(rollback_engine& engine);
	void finish_match_summary(rollback_engine& engine, const peer_match& match, bool completed);
	// Under Wine only: the host_timing row of tick-correction.jsonl when one is due, or the last one at the session's end.
	void write_host_timing(rollback_engine& engine, const peer_match& match, bool end) noexcept;
	// Writes session-peer-stop.json, which asks the host to end the session; true when this call wrote it.
	bool write_peer_stop(peer_state& peer, const std::filesystem::path& directory, const char* reason, u32 remote_reason, u32 remote_tick,
		u64 last_valid_us) noexcept;
} // namespace pbd::session_runtime

#include "pbd_checkpoint_restore.h"
#include "Emu/PBD/emulator/match/pbd_profile_steps.h"

namespace pbd::session_runtime
{
	struct boundary
	{
		rollback_engine& engine;
		peer_match& match;
		replay_playback& playback;
		practice_state& practice;
		spectator_state& spectator;
		ppu_thread& ppu;
		u32& pc;

		void finish(u32 reason) noexcept
		{
			session_runtime::finish(engine, match, reason);
		}
		bool stop_file_written(session_clock::time_point& read_at)
		{
			return session_runtime::stop_file_written(engine.stop_file, read_at);
		}

		// The boundary's work, in order.
		void run();
		bool check_checkpoint_compatibility();
		bool prepare_live_boundary();
		bool open_boundary_presentation();
		void start_match_recording();
		bool reclaim_session_history(u32 index);
		bool claim_practice_history(u32 index);
		bool restore_direct_round(u32 index);
		void finish_fast_playback(u32 index);
		bool run_practice_controls(u32 index);
		void dispatch_tick(u32 index, update_sample& row, session_clock::time_point start);
		bool hold_game_overlay(u32 index);
		bool wait_for_replay_boot();
		bool match_standby();
		bool local_standby();
		void take_stop_request();

		// Session agreement digests run before the shared boundary advances.
		bool sync_random_panel(u32 segment_n);
		void take_segment_digest(u32 segment_n);

		replay_control_result practice_controls_at(u32 index);

		// The original stages, the sound options, the session's start and the in-game overlay.
		replay_control_result game_overlay_controls_at(u32 index, const auto& keep_peer);
		bool open_original_stages();
		bool apply_sound_options();
		bool session_start_sync();
		void record_start_digest(std::string& listing, u32& other_slot);
		bool wait_start_digest(u32 announce);

		// run()'s later steps and where each lives.
		bool session_segment_barrier();
		bool replay_segment_change(const std::array<u32, 2>& now_scene);
		bool peer_segment_change(const std::array<u32, 2>& now_scene);
		u32 prepare_peer_segment(u32 k, const std::array<u32, 2>& now_scene, u32& counter_now);
		bool peer_segment_ready(u32 n, u32 k, u32& target);
		bool abort_segment_wait(u32 n, u32 k, u32 target, bool emu_stopping, bool left_waiting, bool stop_seen, bool lobby_ended);
		bool wait_peer_segment(u32 n, u32 k, u32& target, bool& held, u64& waited);
		bool sync_segment_state(u32 n, u32 k, u32 counter_now, const std::array<u32, 2>& now_scene);
		bool exit_gate(u32 index);
		bool apply_replay_controls(u32 index);
		bool choose_inputs(u32 index, update_sample& row, session_clock::time_point start);
		bool wait_exit_gate(u32 s, u32 b, u32 lag);
		bool exit_gate_decided(u32 s, u32 b, u32 lag);
		bool exit_gate_hold_expired(u32 s, u32 b);
		bool choose_direct_input(u32 index, update_sample& row);
		void choose_practice_input(u32 index, update_sample& row);
		void choose_session_replay_input(u32 index, update_sample& row);
		void choose_peer_input(u32 index, update_sample& row);
		bool update_replay_round(u32 index, bool fighting);

		// Row completion (pbd_rollback_session_run_steps.cpp, pbd_boundary_completion.cpp).
		void complete_row(u32 index, update_sample& row);
		void complete_corrected_row(update_sample& row);
		void write_corrected_row(const update_sample& row);
		void complete_live_row(u32 index, update_sample& row);
		void write_peer_end(u32 index, const update_sample& row);

		// Confirmed publication: the watermark, the retained rows and the recording sinks.
		void replay_refuse(u32 boundary, const char* reason);
		void replay_events(const pbd::match_recording::events& rows);
		void replay_segment(u32 boundary);
		void replay_publish(u32 through);
		void publish_lobby_through(u32 through);
		void publish_through(u32 through);
		void write_mismatch_bundle(s32 failing);

		// Peer input readiness: which ticks run in lockstep and which received inputs are usable.
		bool phase_lockstep(u32 i);
		bool peer_lockstep(u32 i);
		bool all_known_at(u32 now);
		bool remote_left(u32 t);
		bool peer_usable(u32 t, u32 now);
		u16 peer_remote_for(u32 t, u32 now);
		u32 peer_first_unconfirmed(u32 now);
		bool peer_lookahead_wrong(u32 t, u32 now);
		bool peer_lookahead_arrived(u32 index);
		auto peer_first_unusable(u32 now);

		// The local input accepted, sent and recorded, and the datagrams received.
		u32 hash_mask(s64 t);
		bool record_confirmed_hash(u32 boundary, s32 tick, const std::array<u64, 3>& hashes, bool deferred);
		void peer_poll(u32 boundary);
		u64 peer_pause_credit()
		{
			const auto now = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
			return match.peer.link.recovery.paused(now);
		}
		bool peer_wait_expired(session_clock::time_point from, u64 seconds, u64 initial_credit)
		{
			const auto now = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
			const auto start = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(from.time_since_epoch()).count());
			const auto result = match.peer.link.recovery.timeout(start, now, seconds * 1000000, initial_credit);
			if (result == pbd::peer_recovery::wait_result::recovery_exhausted)
			{
				match.peer.fault = "peer_recovery_timeout";
				return true;
			}
			return result == pbd::peer_recovery::wait_result::deadline;
		}
		u16 filter_local_sample(u16 raw, u32 source);
		u16 scripted_local(u32 t, u32 boundary);
		u16 entry_value(u32 t, u32 back);
		void peer_send(u32 boundary);
		void append_outgoing_inputs(pbd::peer_message::input_message& m, u32 boundary);
		void peer_path_commands();

		// The lobby set's commands, its menus and selection, and the session wait.
		void lobby_poll_command();
		void lobby_ignored_fields(const pbd::set_channel::command& command);
		void lobby_display_command(const pbd::set_channel::command& command);
		void lobby_menu_command(const pbd::set_channel::command& command);
		bool lobby_wait_end();
		void publish_vs_cards(u32 scene);
		void publish_set_notices(u32 scene);
		void publish_game_overlay();
		pbd::session_wait::leave_kind session_wait_leave();
		void leave_session_wait(u32 boundary);
		void lobby_selection_audio();
		pbd::select_timer::view select_view();
		bool lobby_set_start();
		void prepare_lobby_clean_start(pbd::lobby_set::clean_start& clean, u32& counter);
		bool accept_lobby_selection();

		// A watcher's boundary: a standby's bind and its end, the clean start and the catch-up pace
		//.
		bool spectator_standby();
		void watch_live_set();
		bool end_spectator_standby(const std::filesystem::path& root, session_clock::time_point from, const char* reason, u32 how);
		bool spectator_start_clean();
		bool spectator_boundary();
		void spectator_pacing(bool fast, bool covered);
		// The run's first end and the code its record names.
		std::pair<u32, const char*> ending() const
		{
			const u32 first = engine.reason.load();
			return {first, first == collecting ? "emulation_stopped" : end_code(first, engine.setup_failure, engine.guard_failure.load())};
		}

		// Replay takeover, rewind and the replay controls: the anchors, the host cursors and the restores
		// (pbd_rollback_session_takeover.cpp, pbd_rollback_session_rewind.cpp, pbd_rollback_session_replay.cpp).
		void save_takeover_host();
		void load_takeover_host(const takeover_host_slot& s);
		bool capture_anchor(takeover_anchor& a, u32 index, const takeover_host_slot& host, bool reserve_journal);
		bool capture_takeover(u32 index);
		void request_takeover_capture(u32 index);
		bool restore_takeover(const char* action, u32 side, u32 from);
		bool restore_anchor(takeover_anchor& a, std::span<takeover_anchor* const> journals, const char* action, u32 side, u32 from);
		void rewind_schedule(u32 index, bool fighting, bool round_start);
		void rewind_capture(u32 index);
		void compress_rewind_points();
		u64 trim_rewind_points(u64 total);
		void rewind_clear();
		void rewind_forget_after(u32 index);
		bool rewind_restore(u32 match_number, u32 frame, u32 round, u32 from, bool exact = false);
		replay_control_result replay_controls_at(u32 index);
		void complete_takeover_bridge(const update_sample& row);
	};
} // namespace pbd::session_runtime

#include "Emu/PBD/emulator/match/pbd_lobby_command_steps.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/rollback/pbd_session_boundary_templates.h"
