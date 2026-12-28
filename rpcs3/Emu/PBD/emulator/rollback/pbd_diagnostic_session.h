#pragma once

// The rollback session's diagnostic extension. Diagnostic builds define the hooks in pbd_diagnostic_session.cpp; player
// builds compile each to its player result here, so callers need no build checks.

#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/PBD/core/replay/pbd_replay_takeover.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <functional>
#include <map>
#include <optional>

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

	// A replay driven without a player (emulator/replay/pbd_replay_script.cpp).
	struct replay_script
	{
		// PBD_SESSION_REPLAY, by recorded segment offsets; see docs/design/session-input-records.md.
		std::map<u32, std::vector<std::array<u32, 3>>> inputs; // segment -> (offset, p1, p2) change points, increasing offsets
		// The authoritative input per tick from its first dispatch, so a correction keeps the replayed input; p1 | p2 << 16.
		std::vector<u32> values;
		u32 end_index = 0; // an untouched replay ends after this many boundaries (0 = at the recording's end)

		// One control action of PBD_REPLAY_CONTROL_TEST.
		struct action
		{
			u32 boundary = 0;
			char kind = 0;
			s32 value = 0;
			u16 word = 0;
		};
		std::vector<action> actions;
		usz next = 0;
		// Words that stand in for this PC's controller and for the taken fighter's.
		std::optional<u16> pad, fighter;
		// What ends a scripted pause: a time, or the single steps still to make.
		session_clock::time_point resume_at{};
		std::optional<u32> steps;
		// The time-up prompt's answer when it was scripted before the prompt shows.
		std::optional<pbd::replay_takeover::action> answer;
	};

	struct diagnostic_state
	{
		roundtrip_state roundtrip;
		replay_script replay;
		// The main thread stands still for hold_ms at boundary hold_index and at the one after it, for the memory probe and the
		// round trip. Only a measured run holds it.
		std::optional<u32> hold_index;
		u32 hold_ms = 100;
		// The boundary whose memory and registers the late probe writes, for comparing two runs; zero for none.
		u32 late_index = 0;
		// Guest-memory snapshots: at these boundaries, at each match's start and 300 boundaries later, and these ranges at each
		// match's start.
		std::vector<u32> dump_indices;
		bool dump_matches = false;
		std::vector<std::pair<u64, u64>> match_snapshot_ranges;
		// PBD_TICK_EFFECT_HASH: whether each tick record hashes the 128 KiB near the effects. Unset, a run without a peer does.
		std::optional<bool> effect_hash;
		// Rolling corrections from the recorded inputs, read roll_delay ticks late, over ticks [roll_begin, roll_end).
		u32 roll_delay = 0, roll_begin = 0, roll_end = 0;
		// The legacy peer window's end; zero keeps the window open, as under the direct policy.
		u32 peer_window_end = 0;
		// A forced correction's predicted port 0 word.
		u16 predict_raw = 0;
		// The boundary the saved-fighter probe checks, if asked for.
		std::optional<u32> saved_fighter_index;
		// Whether a restore suspends every other guest CPU thread, so that no SPU job reads memory in the middle of it.
		bool restore_suspend = false;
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

	struct checkpoint_restore_result;
	struct rollback_engine;
	struct peer_state;
	struct spectator_state;
	struct boundary;
	struct tick_dispatch;
	struct replay_playback;
	struct replay_steps;

	// The hooks the session's code calls without build checks: a diagnostic build defines each in
	// pbd_diagnostic_session.cpp or pbd_replay_script.cpp, a player build gives each its player result here.
	struct diagnostic_hooks
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		// configure()'s steps, in the order configure() runs them.
		static void configure_input_options(rollback_engine& s);
		static void configure_checkpoints(rollback_engine& s);
		static void configure_frame_counter(rollback_engine& s);
		static void configure_ledger(rollback_engine& s);
		static bool configure_legacy_peer_window(rollback_engine& engine, peer_state& peer);
		static void configure_correct_at(rollback_engine& engine, bool peer_enabled);
		static void validate(const rollback_engine& s, bool compiled_capture);
		static const char* open_spectator_trace(spectator_state& spectator);
		// Whether a round trip, rolling corrections or a late probe run, which no other session mode can share.
		static bool experiment_active(const rollback_engine& s);

		// The boundary's steps.
		static bool saved_fighter_probe(boundary& call);
		static update_sample* repeat_sample(rollback_engine& s);
		static bool repeat_entry(tick_dispatch& tick);
		static bool hold_main_thread(tick_dispatch& tick);
		static void hash_effects(rollback_engine& engine, tick_sample& tick, bool online);
		static void write_snapshots(tick_dispatch& tick);
		static void compare_repeat(rollback_engine& s, const update_sample& row);
		static u64 repeat_timebase(rollback_engine& s, u32 pc, u64 live);
		static void choose_branch(boundary& call, update_sample& row);
		static void choose_prediction(boundary& call, u32 index, update_sample& row);
		static bool ledger_trigger(tick_dispatch& tick);
		// Runs `rewind` with the other guest CPU threads suspended; the RSX thread keeps running. False when the restore is to
		// run as usual.
		static bool restore_suspended(const rollback_engine& engine, ppu_thread& ppu, const std::function<void()>& rewind, checkpoint_restore_result& result);
		static void append_poll_ages(pbd::json::object_writer& row, u32 port);

		// The replay script. scripted_pad and scripted_fighter give the word that stands in for `live`, if there is one.
		static void configure_replay_script(rollback_engine& engine, replay_playback& playback);
		static void choose_script_input(boundary& call, u32 index, update_sample& row);
		static u16 scripted_pad(const rollback_engine& engine, u16 live);
		static u16 scripted_fighter(const rollback_engine& engine, u16 live);
		// Runs this boundary's actions; true when one restored another moment and the dispatch has to be left.
		static bool scripted_replay_actions(replay_steps& steps);
		// Whether the script ends this wait of a paused replay, to go on or for one step.
		static bool scripted_replay_release(replay_steps& steps, u32 polls);
		static void forget_scripted_release(rollback_engine& engine);
		static u32 replay_end_index(const rollback_engine& engine);

		// The ledger and legacy peer windows.
		static u32 ledger_delay(const rollback_engine& s);
		static bool ledger_provisional(const rollback_engine& s, u32 index);
		static bool past_peer_window(u32 window_end, u32 arrival_delay, u32 index);
		static u32 peer_window_end(const rollback_engine& s);
		static u16 predicted_word(const rollback_engine& s);

	private:
		static void tick_probe(tick_dispatch& tick, const char* phase);
		static bool restore_hold_origin(tick_dispatch& tick);
		static bool finish_hold_check(tick_dispatch& tick);
		static void resume_repeat(tick_dispatch& tick);
#else
		static void configure_input_options(rollback_engine&) noexcept {}
		static void configure_checkpoints(rollback_engine&) noexcept {}
		static void configure_frame_counter(rollback_engine&) noexcept {}
		static void configure_ledger(rollback_engine&) noexcept {}
		static bool configure_legacy_peer_window(rollback_engine&, peer_state&) noexcept
		{
			return false;
		}
		static void configure_correct_at(rollback_engine&, bool) noexcept {}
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
		static bool hold_main_thread(tick_dispatch&) noexcept
		{
			return false;
		}
		static void hash_effects(rollback_engine&, tick_sample&, bool) noexcept {}
		static void write_snapshots(tick_dispatch&) noexcept {}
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
		static bool restore_suspended(const rollback_engine&, ppu_thread&, const auto&, checkpoint_restore_result&) noexcept
		{
			return false;
		}
		static void append_poll_ages(pbd::json::object_writer&, u32) noexcept {}

		static void configure_replay_script(rollback_engine&, replay_playback&) noexcept {}
		static void choose_script_input(boundary&, u32, update_sample&) noexcept {}
		static u16 scripted_pad(const rollback_engine&, u16 live) noexcept
		{
			return live;
		}
		static u16 scripted_fighter(const rollback_engine&, u16 live) noexcept
		{
			return live;
		}
		static bool scripted_replay_actions(replay_steps&) noexcept
		{
			return false;
		}
		static bool scripted_replay_release(replay_steps&, u32) noexcept
		{
			return false;
		}
		static void forget_scripted_release(rollback_engine&) noexcept {}
		static u32 replay_end_index(const rollback_engine&) noexcept
		{
			return 0;
		}

		static u32 ledger_delay(const rollback_engine&) noexcept
		{
			return 0;
		}
		static bool ledger_provisional(const rollback_engine&, u32) noexcept
		{
			return false;
		}
		static bool past_peer_window(u32, u32, u32) noexcept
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
#endif
	};
} // namespace pbd::session_runtime
