#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/peer/pbd_peer_log.h"
#include "Emu/PBD/core/session/pbd_session_policy.h"
#include "Emu/PBD/core/session/pbd_stage_sync.h"
#include "Emu/PBD/core/session/pbd_voice_health.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/game/pbd_ppu_object_name.h"
#include "Emu/Memory/vm.h"
#include "util/logs.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <span>

LOG_CHANNEL(pbd_fn_log, "PBD fn probe");

namespace pbd::fn_hook
{
	using hook_clock = std::chrono::steady_clock;
	using supported_game::session_sites;
	// Game code the probes in this module act at.
	namespace game_code
	{
		// The voice claim: its entry, its two returns, and the point between its free check and the claim, with the chosen
		// voice in r3.
		inline constexpr u32 voice_claim = 0x342044, voice_chosen = 0x3428b8;
		inline constexpr std::array<u32, 2> voice_claim_returns{0x3420d8, 0x342104};
		inline constexpr std::array<u32, 4> voice_probes{voice_claim, voice_claim_returns[0], voice_claim_returns[1], voice_chosen};
		// The cellGcmSetFlip stub, the flip's tail and the end of the frame's present.
		inline constexpr u32 set_flip = 0x3c53a0, flip_tail = 0x34b9d8, present_end = 0x34bb1c;
		// The weak-handle readiness test (handle id in r4) and the return address of its last call before the VS flow
		// requests the resource load. The VS gate checks the code spans around both before it holds that call.
		inline constexpr u32 readiness_test = 0x2739f4, readiness_before_scene = 0x5b240;
		inline constexpr std::array<pbd::supported_game::address_span, 3> readiness_code{
			{{readiness_test, 0x273ac0}, {0x2734c0, 0x2734d4}, {0x5b234, 0x5b24c}}};
	} // namespace game_code
	namespace detail
	{
		// What the voice hooks know about one game's claims; the next game starts from a fresh one.
		struct voice_leases
		{
			pbd::voice_health::monitor health; // Protected by lease_mutex; never restored with guest memory.
			// Low bits count active and waiting claims. The high bit excludes claims during a restore.
			per_game<u32> activity, owner;
			u32 foreign_active = 0;
			u64 foreign_sequence = 0;
			struct claim_event
			{
				u32 thread = 0, tick = 0, replay = 0, slot = 0;
				bool leave = false;
			};
			claim_event foreign_last; // the newest claim or release that foreign_sequence counts
		};
		// Only the producers share this lock. The disk worker owns no voice or producer lock.
		struct voice_trace_file
		{
			pbd::peer_log::buffered_file<pbd::diagnostics::file> file;
			std::mutex mutex;
			u64 sequence = 0;
		};
		// Voice leases are shared by guest claimers and checkpoint restores; they own only their own state.
		struct voice_state : voice_leases
		{
			bool lock = false;
			std::atomic<u64> claims{0}, contentions{0}, timeouts{0}, faults{0}, fail_stops{0}, restores{0}, restore_refused{0};
			std::atomic<u64> restore_waits{0}, foreign_claim_rewound{0}, balance_errors{0};
			// Short host-only bookkeeping sections; never held across guest code, sleeps, or restore writes.
			std::mutex lease_mutex;
			std::optional<voice_trace_file> trace;
		};
		voice_state& voice_runtime() noexcept;
		bool voice_actions(ppu_thread& ppu, u32 address);

		// Everything but stage_sync belongs to one game, and the next game starts it afresh.
		struct random_state
		{
			// PBD_SESSION_STAGE_SYNC reseeds libc rand() at the exit probe of the load before the battle, before stage objects
			// draw from it.
			// The seed comes from PBD_MATCH_SEED and the match number, so loading history cannot change those draws.
			bool stage_sync = false;
			// PBD_MATCH_SEED replaces the frame counter before the stock match-start reseed (reseed kind: VS 2, arcade 8).
			// Both peers derive it from the session seed and match number; round-start reseeds use their shared counter unchanged.
			bool match_seed_set = false;
			u32 match_seed_base = 0;
			bool direct_match_epoch_applied = false;
			// Mobs created during loading precede the exit reseed and share rand() with per-frame particles. Each batch's
			// first controller init uses the session seed, match number and batch number instead of the loading tick.
			pbd::stage_sync::epoch epoch;
			// Reseeds that a re-executed frame came to (random_event::leave_out_reseed); none should.
			u32 replayed_mob_seeds = 0, replayed_stage_seeds = 0, replayed_match_seeds = 0;
			// Count battle-scene Mersenne Twister draws by caller: the ambient-sound manager seeds it from host data.
			std::map<u32, u64> mt_in_fight;
		};
		random_state& random_runtime() noexcept;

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
			};

			u64 m_max_events = 0;
			std::vector<event_row> m_events;
			usz m_used = 0;
			bool m_overflow = false;
			bool m_origin_set = false;
			hook_clock::time_point m_origin{};
			u64 m_calls = 0, m_skips = 0;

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
			void configure_capacity();

		public:
			void record(ppu_thread& ppu, u32 address, bool replay, bool skip);
			void note_foreign() noexcept
			{
				m_foreign.fetch_add(1, std::memory_order_relaxed);
			}

			auto rows() const noexcept
			{
				return std::span(m_events).first(m_used);
			}
			usz size() const noexcept
			{
				return m_used;
			}
			bool overflowed() const noexcept
			{
				return m_overflow;
			}
			u64 calls() const noexcept
			{
				return m_calls;
			}
			u64 skips() const noexcept
			{
				return m_skips;
			}
			u64 foreign_calls() const noexcept
			{
				return m_foreign.load();
			}
			auto origin_steady_ns() const noexcept
			{
				return m_origin_set ? static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(m_origin.time_since_epoch()).count()) : 0ull;
			}

			bool begin_report() noexcept
			{
				auto expected = report_outcome::unattempted;
				return m_report.compare_exchange_strong(expected, report_outcome::attempted);
			}

			// The next game of this process ends in a folder of its own and leaves its own report there.
			void allow_next_report() noexcept
			{
				m_report.store(report_outcome::unattempted);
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
			const std::string& tag;
			bool early_flush_live;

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
		// The PBD_TEST_* controls: claim delays, skip guard faults and stage steering. config() sets them; guest
		// PPU threads read them.
		struct hook_test_controls
		{
			u64 voice_delay_us = 0;
			std::atomic<u64> voice_delays{0}, voice_stale{0};
			bool skip_guard_taint = false, skip_guard_missing = false;
			u32 steer_stage = 0, select_work = 0, select_players = 0, steer_last_cursor = ~0u, steer_last_mode = ~0u;
		};
#endif

		// What the process was started with: which probes the compiled code has and what a re-executed frame leaves out.
		struct config
		{
			const pbd::session_policy::description launch = pbd::session_policy::read();
#ifdef PBD_DIAGNOSTIC_BUILD
			hook_test_controls test;
#endif

			configured_hooks configured() const noexcept
			{
				return {observed_sites, skippable, tag, early_flush_live};
			}

			bool hud_commit_only = false, hud_contact_only = false;
			std::vector<u32> observed_sites; // compile time: probe only
			std::vector<u32> skippable;      // compile time: probe + skip path
			std::vector<u32> skip;           // run time: which skippable entries are skipped
			// Keeps the player draw live when it would take its RNG-consuming path;
			// unknown or unreadable data vetoes the skip.
			bool gate_player_draw = false;
			// Keeps the stage camera draw live when its mode is 2 or unreadable, since
			// mode 2 writes cache keys the next live frame reads.
			bool gate_stage_camera = false;
			// The session policy's fight skips (session_sites::fight_draws), sorted: skipped in a re-executed tick only while the
			// scene and the pending update say a round is being fought; any other state, or an unreadable one, runs them.
			std::vector<u32> fight_skips;
			// The live early flush publishes PUT at the flip's label handshake before the guest waits for vblank.
			// This requires sys_rsx.cpp's counted flip completions to publish each frame without losing its completion.
			bool early_flush_live = false;
			std::string tag;

			config();
			void configure_observed_sites();
			void configure_skippable();
			void configure_runtime_skips();
			void configure_random_state();
			void name_compiled_code();
		};
		void check_code_addresses(const configured_hooks& c, const std::vector<std::pair<u32, u32>>& code_ranges, std::vector<std::string>& errors);
		config& cfg() noexcept;

		// What the hooks did since the process started, for write_report.
		struct hook_record
		{
			// A game can stop after the loader has selected it but before any hook has been configured.
			std::atomic<const config*> settings{nullptr};
			probe_capture probe;
			u64 skip_vetoed = 0; // by any gate
			u64 gate_stage_skipped = 0, gate_stage_vetoed = 0;
			u64 gate_player_skipped = 0, gate_player_vetoed = 0;
			std::array<u64, 4> gate_player_veto_reason{};
			u64 early_flushes = 0, early_flush_refused = 0;
		};
		inline hook_record recorded;

		// The function hooks' test controls. Player builds answer each with the constant in the #else branch, so the
		// hooks call these without their own #ifdef.
#ifdef PBD_DIAGNOSTIC_BUILD
		void delay_free_check(ppu_thread& ppu, u32 address) noexcept;
		void note_select_screen(ppu_thread& ppu, u32 address, bool replay) noexcept;
#else
		inline void delay_free_check(ppu_thread&, u32) noexcept
		{
		}
		inline void note_select_screen(ppu_thread&, u32, bool) noexcept
		{
		}
#endif
		// A guest word as the hooks read it, on the game's own thread: a page check and a load, without the lock that
		// guest_memory::read takes. `otherwise` when the page cannot be read.
		inline u32 word_or(u32 address, u32 otherwise) noexcept
		{
			return vm::check_addr(address, vm::page_readable, 4) ? +vm::read32(address) : otherwise;
		}

		std::string env_text(const char* name);
		u64 parse_number(const char* name, u64 fallback);
		// The addresses of a setting: in the order given, or sorted and each once.
		std::vector<u32> parse_raw(const char* name);
		std::vector<u32> parse_list(const char* name);
		void sort_unique(std::vector<u32>& addresses);
		extern std::vector<std::string> configuration_errors;
		extern std::vector<std::pair<std::string, std::vector<u32>>> supplied_addresses;
		bool voice_yield(ppu_thread& ppu) noexcept;
		bool voice_enter(ppu_thread& ppu, bool (*yield)(ppu_thread&) noexcept = voice_yield) noexcept;
		void voice_leave(ppu_thread& ppu) noexcept;
		void configure_voice_trace() noexcept;
		void trace_voice(ppu_thread& ppu, u32 address);

		// For the reports: guest addresses as a JSON array of "0x..." strings, and a gate's counts of the verdicts 1 to 3.
		std::string address_list(std::span<const u32> addresses);
		std::string verdict_counts(const std::array<u64, 4>& counts);
	} // namespace detail
} // namespace pbd::fn_hook
