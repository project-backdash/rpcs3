#pragma once

// The rollback session's diagnostic extension. Diagnostic builds define the hooks in pbd_diagnostic_session.cpp; player
// builds compile each to its player result here, so callers need no build checks.

#include "pbd_rollback_session_common.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

namespace pbd::session_runtime
{
#ifdef PBD_DIAGNOSTIC_BUILD
	// The single-instance round trip, repeat and branch tests at the hold boundary.
	struct roundtrip_state
	{
		bool active = false, snapshot_ok = false, locks_free = false, clock_error = false;
		bool repeat_completed = false, repeat_equal = false;
		u32 phase = 0, counter_n = 0, clock_replay = 0;
		u64 restored_bytes = 0, restore_ns = 0;
		std::vector<u8> pages_n, pages_s1, pages_s2;
		owner_context context_n{}, context_s1{};
		std::array<u32, 2> previous_held_n{};
		std::array<u32, 5> saved_battle_counters{};
		std::vector<std::pair<u32, u64>> clock;
		// The repeated tick runs into this row, so the first run's row stays as recorded.
		update_sample repeat_row{};
		bool identity_ok = false, identity_context_equal = false, readback_ok = false;
		u64 identity_written = 0, identity_diff = 0, identity_diff_excluded = 0, readback_diff = 0, readback_diff_excluded = 0;
		// Pass 1 re-executes tick N with branch_raw on port 0, pass 2 with the input script's word.
		bool branch = false, wrong_repeat_completed = false;
		u16 branch_raw = 0;
		u32 pass = 0;
		std::vector<u8> pages_wrong;
		owner_context context_wrong{};
		std::array<u32, 5> battle_counters_mismatch{};
		std::array<u32, 2> wrong_injected{};
	};

	struct diagnostic_state
	{
		roundtrip_state roundtrip;
		// Rolling corrections from the recorded inputs, read roll_delay ticks late, over ticks [roll_begin, roll_end).
		u32 roll_delay = 0, roll_begin = 0, roll_end = 0;
		// The legacy peer window's end; zero keeps the window open, as under the direct policy.
		u32 peer_window_end = 0;
		// A forced correction's predicted port 0 word.
		u16 predict_raw = 0;
		// The boundary the saved-fighter probe checks, if asked for.
		std::optional<u32> saved_fighter_index;
		// Wall time and count of each syscall in the re-executed tick, by syscall number.
		std::array<u64, 1024> syscall_ns{}, syscall_count{};
	};
#endif

	// A switch only a diagnostic build reads. A player build sees it unset and keeps the unset value.
	inline const pbd::env::native_char* diagnostic_switch([[maybe_unused]] const pbd::configuration::environment& input, [[maybe_unused]] std::string_view name)
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		return input.find_native(name);
#else
		return nullptr;
#endif
	}

	inline const char* diagnostic_text([[maybe_unused]] const pbd::configuration::environment& input, [[maybe_unused]] std::string_view name)
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		return input.find(name);
#else
		return nullptr;
#endif
	}

	struct rollback_engine;
	struct peer_match;
	struct practice_state;
	struct spectator_state;
	struct boundary;
	struct tick_dispatch;
	struct replay_steps;
	struct replay_test_action;

	// The hooks the session's code calls without build checks: a diagnostic build defines each in
	// pbd_diagnostic_session.cpp, a player build gives each its player result here.
	struct diagnostic_hooks
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		// configure()'s steps, in the order configure() runs them.
		static void configure_input_options(rollback_engine& s);
		static void configure_checkpoints(rollback_engine& s);
		static void configure_frame_counter(rollback_engine& s);
		static void configure_ledger(rollback_engine& s);
		static bool configure_legacy_peer_window(rollback_engine& engine, peer_match& match);
		static void configure_correct_at(rollback_engine& engine, peer_match& match);
		static void validate(const rollback_engine& s, bool compiled_capture);
		static const char* open_spectator_trace(spectator_state& spectator);
		// Whether a round trip or rolling corrections run, which no other session mode can share.
		static bool experiment_active(const rollback_engine& s);

		// The boundary's steps.
		static bool saved_fighter_probe(boundary& call);
		static update_sample* repeat_sample(rollback_engine& s);
		static bool repeat_entry(tick_dispatch& tick);
		static bool hold_allowed(const rollback_engine& s);
		static void hold_probe(tick_dispatch& tick, const char* phase);
		static bool restore_hold_origin(tick_dispatch& tick);
		static bool finish_hold_check(tick_dispatch& tick);
		static void compare_repeat(rollback_engine& s, const update_sample& row);
		static u64 repeat_timebase(rollback_engine& s, u32 pc, u64 live);
		static void choose_branch(boundary& call, update_sample& row);
		static void choose_prediction(boundary& call, u32 index, update_sample& row);
		static bool ledger_trigger(tick_dispatch& tick);
		static bool scripted_replay_actions(replay_steps& steps);
		static void append_poll_ages(std::string& text, u32 port);

		// The ledger and legacy peer windows.
		static u32 ledger_delay(const rollback_engine& s);
		static bool ledger_provisional(const rollback_engine& s, u32 index);
		static bool past_peer_window(const rollback_engine& engine, const peer_match& match, u32 index);
		static u32 peer_window_end(const rollback_engine& s);
		static u16 predicted_word(const rollback_engine& s);

		// Syscall timing of re-executed ticks.
		static void replay_timing(rollback_engine& s, bool active);
		static void append_syscall_times(rollback_engine& s, std::string& text);
		static bool syscall_timing() noexcept;
		static void syscall_time(u64 code, u64 ns) noexcept;

		static bool dummy_test_complete(const practice_state& practice);

	private:
		static void resume_repeat(tick_dispatch& tick);
		static void scripted_action(replay_steps& steps, const replay_test_action& a);
		static void scripted_playback_action(replay_steps& steps, const replay_test_action& a, bool& handled);
#else
		static void configure_input_options(rollback_engine&) noexcept {}
		static void configure_checkpoints(rollback_engine&) noexcept {}
		static void configure_frame_counter(rollback_engine&) noexcept {}
		static void configure_ledger(rollback_engine&) noexcept {}
		static bool configure_legacy_peer_window(rollback_engine&, peer_match&) noexcept
		{
			return false;
		}
		static void configure_correct_at(rollback_engine&, peer_match&) noexcept {}
		static void validate(const rollback_engine&, bool) noexcept {}
		static const char* open_spectator_trace(spectator_state&) noexcept
		{
			return nullptr;
		}
		static bool experiment_active(const rollback_engine&) noexcept
		{
			return false;
		}

		static bool saved_fighter_probe(boundary&) noexcept
		{
			return false;
		}
		static update_sample* repeat_sample(rollback_engine&) noexcept
		{
			return nullptr;
		}
		static bool repeat_entry(tick_dispatch&) noexcept
		{
			return false;
		}
		static bool hold_allowed(const rollback_engine&) noexcept
		{
			return true;
		}
		static void hold_probe(tick_dispatch&, const char*) noexcept {}
		static bool restore_hold_origin(tick_dispatch&) noexcept
		{
			return false;
		}
		static bool finish_hold_check(tick_dispatch&) noexcept
		{
			return false;
		}
		static void compare_repeat(rollback_engine&, const update_sample&) noexcept {}
		static u64 repeat_timebase(rollback_engine&, u32, u64 live) noexcept
		{
			return live;
		}
		static void choose_branch(boundary&, update_sample&) noexcept {}
		static void choose_prediction(boundary&, u32, update_sample&) noexcept {}
		static bool ledger_trigger(tick_dispatch&) noexcept
		{
			return false;
		}
		static bool scripted_replay_actions(replay_steps&) noexcept
		{
			return false;
		}
		static void append_poll_ages(std::string&, u32) noexcept {}

		static u32 ledger_delay(const rollback_engine&) noexcept
		{
			return 0;
		}
		static bool ledger_provisional(const rollback_engine&, u32) noexcept
		{
			return false;
		}
		static bool past_peer_window(const rollback_engine&, const peer_match&, u32) noexcept
		{
			return false;
		}
		static u32 peer_window_end(const rollback_engine&) noexcept
		{
			return 0;
		}
		static u16 predicted_word(const rollback_engine&) noexcept
		{
			return 0;
		}

		static void replay_timing(rollback_engine&, bool) noexcept {}
		static void append_syscall_times(rollback_engine&, std::string&) noexcept {}
		static bool syscall_timing() noexcept
		{
			return false;
		}
		static void syscall_time(u64, u64) noexcept {}

		static bool dummy_test_complete(const practice_state&) noexcept
		{
			return false;
		}
#endif
	};
} // namespace pbd::session_runtime
