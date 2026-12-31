#pragma once

// One boundary call: the owner PPU at the game's frame boundary, the stage pc, the run's rollback engine and the state of
// each mode. Only the selected PPU makes one, and its references expire with the call.

#include "Emu/PBD/emulator/rollback/pbd_tick_call.h"
#include "Emu/PBD/emulator/replay/pbd_replay_playback.h"
#include "Emu/PBD/emulator/match/pbd_spectator_state.h"
#include "Emu/PBD/emulator/practice/pbd_practice_state.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"
#include "Emu/PBD/emulator/practice/pbd_practice_memory.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_restore.h"

#include <functional>
#include <optional>

namespace pbd::session_runtime
{
	// The parts of configure() a held game repeats at its bind, and the throw break rule's playback and round start.
	bool watcher_mode(const rollback_engine& engine, bool peer_enabled, const replay_state& replay, bool practice_enabled);
	pbd::spectator_standby::policy watcher_policy(const session_state& session, const battle_clock_state& battle_clock);
	const char* accept_spectator(rollback_engine& engine, bool peer_enabled, const replay_state& replay, practice_state& practice,
		spectator_state& spectator, const std::filesystem::path& root, pbd::spectator::manifest&& manifest);
	// Whether this game's inputs come from a match that still runs, not from a recorded file.
	inline bool follows_live_match(const pbd::direct_match& direct_match, const spectator_state& spectator) noexcept
	{
		return spectator.channel && (!direct_match.enabled() || direct_match.live_inputs());
	}
	void configure_throw_break_playback(const pbd::direct_match& direct_match, pbd::throw_break::session_state& throw_break,
		bool peer_enabled, const practice_state& practice, const spectator_state& spectator) noexcept;
	std::optional<pbd::throw_break::lookahead_setting> throw_break_round_start(const pbd::throw_break::session_state& state, const tick_rows& rows,
		bool round) noexcept;
	void configure_lobby_channel(rollback_engine& engine, peer_match& match, replay_playback& playback, const practice_state& practice,
		const std::filesystem::path& root, bool late_bound = false);
	void configure_match_replay(rollback_engine& engine, replay_playback& playback);
	void configure_live_recording(rollback_engine& engine, peer_match& match, replay_playback& playback, const practice_state& practice);
	void start_peer_receiver(const checkpoint_state& checkpoint, const session_state& session, peer_state& peer);
	void check_start_observations(rollback_engine& engine, const std::string& players_hash);
	void check_start_state(rollback_engine& engine);
	void finish_match_summary(rollback_engine& engine, const peer_state& peer, bool completed);
	// Writes session-peer-stop.json, which asks the host to end the session; true when this call wrote it.
	bool write_peer_stop(peer_state::link_state& link, u32 role, u32 session, const std::filesystem::path& directory, const char* reason,
		u32 remote_reason, u32 remote_tick, u64 last_valid_us, const std::function<bool()>& current = {}) noexcept;
} // namespace pbd::session_runtime

namespace pbd::session_runtime
{
	struct confirmed_rows;
	struct lobby_session;
	struct peer_session;
	struct replay_session;
	struct segment_agreement;
	struct spectator_session;

	// Only for this owner's pre-update pass. The next callback, including a restored entry at the same
	// index, starts empty. A failed transfer leaves the next reader free to sample the guest.
	class match_pass
	{
		void refresh_after_wait() const noexcept;
		mutable u64 generation = 0;
		mutable std::optional<u32> pending;
		mutable std::optional<std::array<u32, 2>> wins;

	public:
		std::optional<u32> pending_phase() const noexcept;
		void read_score(pbd::match_recording::observation& observed) const noexcept;

		bool read_pending_phase(u32& word) const noexcept
		{
			const auto value = pending_phase();
			if (value)
				word = *value;
			return value.has_value();
		}
	};

	struct boundary : session_step
	{
		replay_playback& playback;
		practice_state& practice;
		spectator_state& spectator;
		ppu_thread& ppu;
		const u32 pc;
		match_pass match_view{};

		// The start of a live frame. A frame that a correction runs again reaches the same instruction and is not one.
		bool fresh_boundary() const noexcept
		{
			return pc == boundary_pc && !engine.update_active && !engine.reexecution.active();
		}

		// The replay's controls, kept moments and restores at this boundary.
		replay_session replays() noexcept;
		// Ends the run when a restore failed after it wrote to the game; true then, and nothing more may run on that game.
		bool end_failed_restore() noexcept
		{
			if (engine.session.pending_end != guard_failed)
				return false;
			finish(engine.session.pending_end);
			return true;
		}

		// The lobby set's part of this boundary, and a watcher's.
		lobby_session lobby() noexcept;
		spectator_session watcher() noexcept;
		// The peer link, and which of the inputs it brought this boundary may use.
		peer_session peer() noexcept;
		input_readiness readiness() const noexcept
		{
			return {engine, match.peer};
		}
		// What the two PCs agree on before the game goes on: the session's start, each new segment and the end of a load.
		segment_agreement segments() noexcept;
		// The rows that this boundary confirms.
		confirmed_rows confirmed() noexcept;

		// The boundary's work: run() runs the steps in order, then ends the callback. A step of run_steps that returns true
		// leaves the tick: the steps after it do not run, and nothing is dispatched for this boundary.
		void run();
		void run_steps();
		bool check_checkpoint_compatibility();
		bool prepare_live_boundary();
		void open_boundary_presentation();
		void start_match_recording();
		bool reclaim_session_history(u32 index);
		bool claim_practice_history(u32 index);
		bool run_practice_controls(u32 index);
		void dispatch_tick(u32 index, update_sample& row, session_clock::time_point start);
		bool hold_game_overlay(u32 index);
		bool wait_for_replay_boot();
		bool refuse_replay_boot(const char* reason);
		bool match_standby();
		bool local_standby();
		void take_stop_request();

		replay_control_result practice_controls_at(u32 index);

		// The original stages and the sound options.
		bool open_original_stages();
		bool apply_sound_options();
		bool finish_sound_options(const pbd::sound_options::application_result& result);

		// run()'s later steps.
		bool apply_replay_controls(u32 index);
		bool choose_inputs(u32 index, update_sample& row, session_clock::time_point start);
		bool choose_direct_input(u32 index, update_sample& row);
		void choose_practice_input(u32 index, update_sample& row);
		void choose_peer_input(u32 index, update_sample& row);

		// Row completion (pbd_boundary_completion.cpp).
		void complete_row(u32 index, update_sample& row);
		void complete_corrected_row(update_sample& row);
		u32 corrected_rows_end();
		void complete_live_row(u32 index, update_sample& row);
		bool final_at_once(u32 index);
		void publish_live_stats(u32 index, const update_sample& row);
		void end_after(u32 index);
	};
} // namespace pbd::session_runtime
