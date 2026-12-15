#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_voice_health.h"
#ifdef PBD_DIAGNOSTIC_BUILD
#include "Emu/PBD/core/session/pbd_freeze_rematch.h"
#endif

#include "Emu/PBD/core/session/pbd_session_policy.h"

#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_boot_request.h"
#include "Emu/PBD/emulator/replay/pbd_live_replay.h"
#include "Emu/PBD/emulator/match/pbd_direct_match.h"
#include "Emu/PBD/core/game/pbd_function_hook_config.h"
#include "Emu/PBD/emulator/game/pbd_ppu_object_name.h"
#include "Emu/PBD/core/rollback/pbd_skip_guard.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_menu.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/replay/pbd_replay_entry.h"
#include "Emu/PBD/emulator/match/pbd_pick_transition.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/game/pbd_game_lifecycle.h"
#include "Emu/PBD/core/rollback/pbd_owner_timeline.h"
#include "Emu/PBD/core/match/pbd_rematch.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include "Emu/Memory/vm.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/lv2/sys_semaphore.h"
#include "Emu/Cell/lv2/sys_timer.h"
#include "Emu/Memory/vm_locking.h"

#include "Utilities/File.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <filesystem>
#include <mutex>
#include <set>
#include <span>
#include <thread>
#include "util/sysinfo.hpp"

LOG_CHANNEL(pbd_fn_log, "PBD fn probe");

#ifdef PBD_DIAGNOSTIC_BUILD
void pbd_dump_ppu_jit_map(const std::string& path); // PPUThread.cpp
#endif

namespace pbd::fn_hook
{
	using hook_clock = std::chrono::steady_clock;
	namespace detail
	{
		// Voice leases are shared by guest claimers and checkpoint restores; they own only their own state.
		struct voice_state
		{
			pbd::voice_health::monitor health; // Protected by lease_mutex; never restored with guest memory.
			bool lock = false;
			u64 timeout_us = 250000;
			// Diagnostic containment is separately opt-in. Its watchdog terminates the host process if the authenticated
			// no-save main-thread stop has not completed by the bounded deadline.
			bool fatal_timeout = false;
			u64 fatal_deadline_ms = 2000;
			std::atomic<bool> fatal_armed{false};
			std::atomic<u32> fatal_thread{0}, fatal_instruction{0};
			std::atomic<u64> fatal_generation{0};
			std::atomic<u64> fatal_outcomes{0}, fatal_late_events{0}, fatal_watchdog_exits{0};
			// Low bits count ALL active claims (including fail-open ones); high bit excludes claims during a restore.
			std::atomic<u32> activity{0}, owner{0};
			std::atomic<u64> claims{0}, contentions{0}, timeouts{0}, faults{0}, fail_stops{0}, restores{0}, restore_refused{0};
			std::atomic<u64> restore_waits{0}, foreign_claim_rewound{0}, balance_errors{0};
			// Short host-only bookkeeping sections; never held across guest code, sleeps, or restore writes.
			std::mutex lease_mutex;
			u32 foreign_active = 0;
			u64 foreign_sequence = 0;
			struct marker
			{
				u64 sequence;
				u32 thread, tick, replay, kind, slot;
			};
			std::vector<marker> foreign_events;
		};
		voice_state& voice_runtime() noexcept;
		std::optional<hook_action> voice_actions(ppu_thread& ppu, u32 address);

		// Validation needs the enabled features and their probe sites, never the generator's live state.
		struct random_requirements
		{
			const bool& match_seed_set;
			const bool& stage_sync;
			const bool& draw_diagnostics;
			const bool& keyed_draws;
			const std::vector<std::pair<u32, u32>>& fence;
			const std::vector<u32>& rng_audit;
			const u32& rng_repair;
			const u32& rng_exit;
		};

		struct random_state
		{
			random_requirements requirements() const noexcept
			{
				return {match_seed_set, stage_sync, draw_diagnostics, keyed_draws, fence, rng_audit, rng_repair, rng_exit};
			}

			// PBD_FN_RNG_REPAIR: a dispatcher task whose live random state is put back when a re-executed frame skips
			// it.
			u32 rng_repair = 0, rng_exit = 0x25b5fc, rng_offset = pbd::supported_game::random_tls::seed_before_r13;
			bool rng_inside = false;
			u32 rng_inside_tick = 0;
			// Last reported restore tick; another skip at that index has no unambiguous live-state mapping.
			u32 rng_window_tick = 0xffffffffu;
			// The session digests the generator as its seed word plus its TLS tail, so the restore
			// covers exactly those two spans.
			static constexpr u32 rng_tail_offset = pbd::supported_game::random_tls::flag_after_r13, rng_tail_size = pbd::supported_game::random_tls::tail_bytes;
			struct rng_slot
			{
				u32 tick = 0xffffffffu;
				u32 seed = 0;
				std::array<u8, rng_tail_size> tail{};
			};
			std::array<rng_slot, 256> rng_after{}; // tick -> generator state the live pass left behind
			u64 rng_recorded = 0, rng_applied = 0, rng_missing = 0;
			// PBD_FN_RNG_FENCE / PBD_FN_RNG_FENCE_EXIT pair probed entries and returns. Saving and restoring the 137-byte
			// TLS generator around each call removes its draws in both passes, changing the stock sequence on every peer.
			std::vector<std::pair<u32, u32>> fence;
			// PBD_MATCH_SEED replaces the frame counter before the stock match-start reseed (reseed kind: VS 2, arcade 8).
			// Both peers derive it from the session seed and match number; round-start reseeds use their shared counter unchanged.
			bool match_seed_set = false;
			u32 match_seed_base = 0;
			bool direct_match_epoch_applied = false;
			// PBD_SESSION_STAGE_SYNC reseeds libc rand() at scene 12's exit probe, before stage objects draw from it.
			// The seed comes from PBD_MATCH_SEED and the match number, so loading history cannot change those draws.
			bool stage_sync = false;
			// Mobs created during loading precede the exit reseed and share rand() with per-frame particles. Each batch's
			// first controller init uses the session seed, match number and batch number instead of the loading tick.
			pbd::stage_sync::epoch epoch;
			bool draw_diagnostics = false;
			bool keyed_draws = false;
			u64 keyed = 0;
			struct draw_frame
			{
				u32 start = 0, end = 0, lr = 0, r1 = 0;
			};
			std::vector<draw_frame> draw_stack;
			// PBD_FN_RNG_AUDIT records live generator changes at the entry's return address and stack pointer without guest writes.
			// Statistics are grouped by entry and match; unwound calls are unmatched and return sites are recorded per entry.
			std::vector<u32> rng_audit;
			struct audit_frame
			{
				u32 entry = 0, r1 = 0, lr = 0, tick = 0;
				std::array<u8, 137> tls{};
				bool read = false;
				u32 drew = 0;
			};
			std::vector<audit_frame> audit_stack;
			struct audit_stat
			{
				u64 calls = 0, matched = 0, unmatched = 0, advanced = 0, steps = 0, max_steps = 0, drew_rand = 0, drew_lcg = 0, drew_mt = 0;
				u32 first_advanced_tick = ~0u;
			};
			// Count battle-scene Mersenne Twister draws by caller: the ambient-sound manager seeds it from host data.
			std::map<u32, u64> mt_in_fight;
			// A call advances when its TLS generator changes or a probed rand/LCG/MT core runs inside its bracket.
			std::map<std::pair<u32, u32>, audit_stat> audit_stats;
			std::map<u32, std::set<u32>> audit_returns;
			u64 audit_overflow = 0, audit_unreadable = 0;
			static constexpr u32 gen_seed_at = pbd::supported_game::random_tls::seed_before_r13; // below the thread pointer
			static constexpr u32 gen_flag_at = pbd::supported_game::random_tls::flag_after_r13;  // above it: flag byte, then (at +4) the last word and the table
			u32 fence_depth = 0, fence_entry_open = 0;
			u64 fence_sp = 0;
			u32 saved_seed = 0, saved_last = 0;
			u8 saved_flag = 0;
			std::array<u32, 32> saved_table{};
			u64 fence_opened = 0, fence_restored = 0, fence_idle = 0, fence_faults = 0;
			std::array<u64, 66> fence_draws{}; // [n] = fences whose code advanced the LCG n times; [65] = more than 64
		};
		random_state& random_runtime() noexcept;

		class task_dispatch_plan
		{
			// Each site pairs a guest instruction with its function-slot offset (exec 0x08, draw/cull 0x0c/0x10).
			// Preserve supplied order, including repeated sites.
			std::vector<std::pair<u32, u32>> m_sites;
			std::vector<u32> m_skippable_tasks;

			friend struct config;
			void configure();

		public:
			const auto& sites() const noexcept { return m_sites; }
			const auto& skippable_tasks() const noexcept { return m_skippable_tasks; }

			bool permits_skip(u32 task) const
			{
				return !m_skippable_tasks.empty() && std::binary_search(m_skippable_tasks.begin(), m_skippable_tasks.end(), task);
			}
		};

		// The owner PPU records rows. Other PPU threads only increment the foreign-call counter.
		class probe_capture
		{
			struct event_row
			{
				u32 address;
				u32 tick;
				u32 flags; // bit 0 re-execution, bit 1 the probe answered "skip"
				u64 ns;
				u64 reg0;
				u64 reg1;
				u64 cyc; // PBD_OWNER_TIMELINE=1 only: the owner's host thread cycles at this event
			};

			int m_reg0 = -1, m_reg1 = -1;
			u64 m_max_events = 0;
			std::vector<event_row> m_events;
			usz m_used = 0;
			bool m_overflow = false;
			bool m_origin_set = false;
			hook_clock::time_point m_origin{};
			u64 m_calls = 0, m_skips = 0, m_ignored_skips = 0;

			enum class report_outcome
			{
				unattempted,
				attempted,
				succeeded,
				failed
			};
			std::atomic<report_outcome> m_report{report_outcome::unattempted};
			std::atomic<u64> m_foreign{0};

			friend struct config;
			void configure_registers();
			void configure_capacity();
			void allocate_events();

		public:
			void record(ppu_thread& ppu, u32 address, bool replay, bool skip, u32 task);
			void note_ignored_skip() noexcept { m_ignored_skips++; }
			void note_foreign() noexcept { m_foreign.fetch_add(1, std::memory_order_relaxed); }

			int register0() const noexcept { return m_reg0; }
			int register1() const noexcept { return m_reg1; }
			auto rows() const noexcept { return std::span(m_events).first(m_used); }
			usz size() const noexcept { return m_used; }
			bool overflowed() const noexcept { return m_overflow; }
			u64 calls() const noexcept { return m_calls; }
			u64 skips() const noexcept { return m_skips; }
			u64 ignored_skips() const noexcept { return m_ignored_skips; }
			u64 foreign_calls() const noexcept { return m_foreign.load(); }
			auto origin_steady_ns() const noexcept
			{
				return m_origin_set ? static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(m_origin.time_since_epoch()).count()) : 0ull;
			}

			bool begin_report() noexcept
			{
				auto expected = report_outcome::unattempted;
				return m_report.compare_exchange_strong(expected, report_outcome::attempted);
			}

			void finish_report(bool succeeded) noexcept
			{
				m_report.store(succeeded ? report_outcome::succeeded : report_outcome::failed);
			}
		};

		// A loader or translator can inspect the parsed settings before a title is armed.
		// Borrow the existing lists so the JIT's references stay valid for the process lifetime.
		struct configured_hooks
		{
			const std::vector<u32>& observed_sites;
			const std::vector<u32>& skippable;
			const task_dispatch_plan& tasks;
			const std::string& tag;
			const bool& blocking_loads;
			const bool& early_flush_live;

			pbd::ppu_object_name::hook_lists sites() const noexcept
			{
				return {observed_sites, skippable};
			}

			bool requested() const noexcept
			{
				return !observed_sites.empty() || !skippable.empty();
			}
		};

#ifdef PBD_DIAGNOSTIC_BUILD
		// The PBD_TEST_* controls: claim delays, a held foreign claimer, a dropped fault stop, forced camera draws and replayed
		// flushes, skip guard faults, stage steering and a held Rematch. config() sets them; guest PPU threads read them.
		struct hook_test_controls
		{
			u64 voice_delay_us = 0;
			std::atomic<u64> voice_delays{0}, voice_stale{0};
			// Holds exactly one foreign claimer after it owns the host critical section.
			u64 rendezvous_us = 0;
			u32 rendezvous_tick = 0;
			std::atomic<bool> rendezvous_armed{true};
			std::atomic<u64> rendezvous_entered{0}, rendezvous_released{0};
			bool drop_main_stop = false;
			std::atomic<u64> main_stops_dropped{0};
			bool flush_replayed = false;
			// Every N-th re-executed camera draw skip is vetoed, to run the original call.
			u64 stage_camera_force = 0, stage_camera_calls = 0, stage_camera_forced = 0;
			bool skip_guard_taint = false, skip_guard_missing = false;
			u32 steer_stage = 0, select_work = 0, select_players = 0, steer_last_cursor = ~0u, steer_last_mode = ~0u;
			pbd::freeze_probe::rematch_stall rematch_freeze;
		};
#endif

		struct config
		{
			const pbd::session_policy::description launch = pbd::session_policy::read();
#ifdef PBD_DIAGNOSTIC_BUILD
			hook_test_controls test;
#endif

			configured_hooks configured() const noexcept
			{
				return {observed_sites, skippable, tasks, tag, blocking_loads, early_flush_live};
			}

			std::vector<u32> observed_sites; // compile time: probe only
			std::vector<u32> skippable;      // compile time: probe + skip path
			std::vector<u32> skip;           // run time: which skippable entries are skipped
			// PBD_FN_SKIP_UNLESS=entry:address[,...] permits a skip only when the corresponding guest word is readable and zero.
			std::vector<std::pair<u32, u32>> skip_unless;
			u64 skip_vetoed = 0;
			// PBD_FN_SKIP_GATE=player_draw keeps the player draw live when it would take its RNG-consuming path;
			// unknown or unreadable data vetoes the skip.
			bool gate_player_draw = false;
			// PBD_FN_SKIP_GATE=stage_camera keeps the stage camera draw live when its mode is 2 or unreadable, since
			// mode 2 writes cache keys the next live frame reads.
			bool gate_stage_camera = false;
			// The session policy's fight skips (replay_fight_skips), sorted: skipped in a re-executed tick only while the
			// scene and the pending update say a round is being fought; any other state, or an unreadable one, runs them.
			std::vector<u32> fight_skips;
			u64 gate_fight_skipped = 0, gate_fight_vetoed = 0;
			u64 gate_stage_skipped = 0, gate_stage_vetoed = 0;
			u64 gate_stage_live_mode2 = 0;
			u32 gate_stage_first_mode2_tick = 0xffffffffu; // live calls that would be vetoed (discovery)
			u64 gate_player_skipped = 0, gate_player_vetoed = 0;
			// PBD_FN_SKIP_GATE=effects_draw permits skipping the effects draw only when its kill path cannot run: verdict 1 =
			// kill table value 2, 2 = unknown object type, 3 = invalid index or unreadable data; 0 permits the skip.
			bool gate_effects_draw = false;
			u64 gate_effects_skipped = 0, gate_effects_vetoed = 0, gate_effects_live_calls = 0;
			std::array<u64, 4> gate_effects_live_would_veto{}, gate_effects_veto_reason{};
			u64 gate_player_live_calls = 0;
			std::array<u64, 4> gate_player_live_would_veto{}, gate_player_veto_reason{};
			u32 gate_player_first_live_veto_tick = 0xffffffffu;
			task_dispatch_plan tasks;
			// The live early flush publishes PUT at the flip's label handshake before the guest waits for vblank.
			// This requires sys_rsx.cpp's counted flip completions to publish each frame without losing its completion.
			bool early_flush_live = false;
			u64 early_flushes = 0, early_flush_refused = 0;
			std::atomic<u64> latest_flip_tag_sequence{0};
			// PBD_SESSION_BLOCKING_LOADS waits up to three seconds at the worker semaphore and decoder status polls outside
			// battle, keeping loading frames and stage simulation independent of host speed.
			bool blocking_loads = false;
			// Session exit gate: the node whose state word is masked for the current readiness test (0 = none).
			u32 gate_node = 0;
			bool skip_guard = false, skip_guard_record = false;
			bool skip_guard_subset = false;
			std::vector<u32> guard_entries;
			skip_guard_history guard_history;
			std::string tag;
			probe_capture probe;

			config();
			void configure_observed_sites();
			void configure_skippable();
			void configure_skip_guard();
			void configure_runtime_skips();
			void configure_dispatch();
			void configure_random_state();
		};
		void check_code_addresses(const configured_hooks& c, const std::vector<std::pair<u32, u32>>& code_ranges, std::vector<std::string>& errors);
		config& cfg() noexcept;

		// What the reports print for the test controls: zero in player builds, which have none.
		struct hook_test_counts
		{
			u64 voice_delay_us = 0, voice_delays = 0, voice_stale = 0;
			u64 rendezvous_us = 0, rendezvous_entered = 0, rendezvous_released = 0;
			u32 rendezvous_tick = 0;
			bool drop_main_stop = false;
			u64 main_stops_dropped = 0;
			u64 stage_camera_forced = 0;
			bool skip_guard_taint = false, skip_guard_missing = false;
		};

		// The function hooks' test controls. Player builds answer each with the constant in the #else branch, so the
		// hooks call these without their own #ifdef.
#ifdef PBD_DIAGNOSTIC_BUILD
		hook_test_counts test_counts() noexcept;
		// A re-executed stage camera draw that runs instead of being skipped.
		bool force_camera_draw() noexcept;
		bool taint_skip_guard() noexcept;
		bool skip_guard_history_missing() noexcept;
		// Publish PUT at the flip tail of re-executed frames too.
		bool flush_replayed_frames() noexcept;
		// True when a voice fault must not schedule the main-thread stop.
		bool drop_fault_stop() noexcept;
		void hold_foreign_claimer(ppu_thread& ppu, bool voice_owned) noexcept;
		void delay_free_check(ppu_thread& ppu, u32 address) noexcept;
		void note_select_screen(ppu_thread& ppu, u32 address, bool replay) noexcept;
		// True when the held Rematch PPU was stopped while it waited.
		bool stall_rematch(ppu_thread& ppu, bool rematch_init, bool replay);
#else
		inline hook_test_counts test_counts() noexcept
		{
			return {};
		}
		inline bool force_camera_draw() noexcept
		{
			return false;
		}
		inline bool taint_skip_guard() noexcept
		{
			return false;
		}
		inline bool skip_guard_history_missing() noexcept
		{
			return false;
		}
		inline bool flush_replayed_frames() noexcept
		{
			return false;
		}
		inline bool drop_fault_stop() noexcept
		{
			return false;
		}
		inline void hold_foreign_claimer(ppu_thread&, bool) noexcept
		{
		}
		inline void delay_free_check(ppu_thread&, u32) noexcept
		{
		}
		inline void note_select_screen(ppu_thread&, u32, bool) noexcept
		{
		}
		inline bool stall_rematch(ppu_thread&, bool, bool)
		{
			return false;
		}
#endif
		std::string env_text(const char* name);
		u64 parse_number(const char* name, u64 fallback);
		extern std::vector<std::string> configuration_errors;
		extern std::vector<std::pair<std::string, std::vector<u32>>> supplied_addresses;
		hook_action voice_enter(ppu_thread& ppu) noexcept;
		void voice_leave(ppu_thread& ppu) noexcept;
		extern thread_local u32 voice_slot;
		void trace_voice(ppu_thread& ppu, u32 address);
	} // namespace detail
} // namespace pbd::fn_hook
