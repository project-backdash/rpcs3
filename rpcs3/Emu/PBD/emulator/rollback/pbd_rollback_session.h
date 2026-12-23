#pragma once

#include "Emu/Cell/PPUInterpreter.h"
#include "Emu/PBD/core/input/pbd_input_taps.h"
#include "Emu/PBD/core/game/pbd_code_digest.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/core/util/pbd_env.h"

#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace pbd::session_runtime
{
	struct rollback_engine;
	struct peer_match;
	struct replay_playback;
	struct practice_state;
	struct spectator_state;
	struct setup_inputs;
	struct diagnostic_hooks;
	struct record_writer;
}

namespace pbd::practice
{
	struct lesson_game;
}
enum class thread_state : u32;
namespace pbd::spectator
{
	struct manifest;
}
namespace pbd::spectator_standby
{
	struct policy;
}

// Session state upstream hot paths read with one load each: interpreter stores, the fault handler, syscalls and the
// hooks.
extern std::atomic<bool> g_pbd_tick_undo_enabled;
// Reports a store that bypasses page protection (reservation stores and dcbz write through the sudo alias).
void pbd_tick_undo_store(ppu_thread& ppu, u64 address, u32 bytes) noexcept;
// Raised while pages are write-protected for capture, so the fault handler asks the session before the guest's handler.
extern std::atomic<bool> g_pbd_fault_capture_active;
// One bit per guest page that is armed; the fault handler tests it before it calls pbd_tick_write_fault.
extern u64 g_pbd_fault_bits[16384];
bool pbd_tick_write_fault(u32 addr) noexcept;                             // true: captured or already handled, retry the store
void pbd_tick_pages_remapped(u32 addr, u32 size, bool writable) noexcept; // vm map / unmap / protect replaced host protection
// Raised over the whole of every re-executed frame, from the restore to the entry of the closing live tick.
extern std::atomic<bool> g_pbd_replay_frame;
// Raised while an in-memory replay anchor is live; lifecycle syscalls are counted against it.
extern std::atomic<bool> g_pbd_takeover_anchor_live;
extern std::atomic<u64> g_pbd_takeover_lifecycle_syscalls;
void pbd_takeover_note_syscall(u64 code) noexcept;
// The timebase the savestate restored (sys_time.cpp); the battle clock anchors on it.
extern u64 g_pbd_restored_timebase;
extern bool g_pbd_restored_timebase_valid;
// Raised only by a diagnostic build while the owner re-executes a corrected tick; the syscall path then times each call.
extern std::atomic<bool> g_pbd_replay_timing;
bool pbd_replay_syscall_timing() noexcept;
void pbd_replay_syscall_time(u64 code, u64 ns) noexcept;
// When the game and the host pad handlers last read each pad, in steady_clock nanoseconds.
extern std::atomic<s64> g_pbd_pad_getdata_ns[2];
extern std::atomic<s64> g_pbd_pad_poll_ns;
// PBD_JIT_COPY16, read once: the unrolled copy loops (PPUTranslator.cpp), which the object names list.
bool pbd_jit_copy16_enabled();

u16 pbd_local_pad_word() noexcept; // Modules/pbd_pad_words.cpp: this PC's controller, for the replay controls
// The same for one reader that reads it once per frame: a button tapped since that reader's previous read reads as held.
u16 pbd_local_pad_word(pbd::input_taps::reader reader) noexcept;
std::array<u16, 2> pbd_replay_pad_words() noexcept;   // Both real controllers, read under one pad lock.
// Both controllers' D-pad with the left stick left out, for the HUD button, which never reads a stick.
u16 pbd_replay_dpad_word() noexcept;
std::optional<u16> pbd_local_pad_word_try() noexcept; // the same without waiting for the pad lock (the game window's GUI thread)
// A watcher's own controllers as one canonical word (Input/pbd_pad_spectator.cpp); 0 outside spectating, without the
// window focus, or with no pad.
u16 pbd_spectator_pad_word() noexcept;
// The same buttons with the left stick left out of the directions: the HUD button reads D-pad Up from it.
u16 pbd_spectator_dpad_word() noexcept;

namespace pbd
{
	namespace test
	{
		struct held_match_fixture;
		struct peer_wait_fixture;
		struct practice_moment_fixture;
	} // namespace test

	namespace match_bind
	{
		struct configuration;
	}
	namespace practice_store
	{
		struct memory;
	}

	// The session at the game's frame boundary: input delay, guest-state checkpoints and restore, re-execution, peer link.
	class rollback_session
	{
	public:
		static constexpr std::array<u32, 4> pcs{pbd::supported_game::boundary_pc, 0x12f80, 0x12ec0, 0x12efc};
		// The translator reads its own module. Live callbacks read the same span from guest memory.
		template <typename Read>
		static bool slot_word_matches(int slot, Read read) noexcept
		{
			using watch = code_digest::remembered_word<4>;
			static thread_local constinit std::array<watch, pcs.size()> watches{{watch{code_digest::parse("63a2dd22650f12429a205f4d6894e7411620e428567b72e4f390db73b253bd30")},
				watch{code_digest::parse("9b70119cdda22c5a6ab618ba455786472ac11679a3390cd38154a02485fd4c80")},
				watch{code_digest::parse("bd3d19c4126fefb880132b337f95c5671a2b576b05bb27e6a0282823de051651")},
				watch{code_digest::parse("e476110af8f1f8471b136c0f9080e40afa2f082f3188be4f1c9be0ba49bcbb5f")}}};
			if (slot < 0 || static_cast<usz>(slot) >= watches.size())
				return false;
			std::array<u32, 4> words{};
			for (u32 i = 0; i < words.size(); ++i)
				if (!read(i * 4, words[i]))
					return false;
			return watches[static_cast<usz>(slot)].matches(words);
		}
		static constexpr u32 max_updates = 65536; // Physical history capacity; continuous sessions retain absolute tick identities.
		static constexpr int slot_for(u32 address) noexcept
		{
			for (u32 index = 0; index < pcs.size(); index++)
				if (pcs[index] == address)
					return index;
			return -1;
		}

		rollback_session() noexcept;
		~rollback_session();
		rollback_session(const rollback_session&) = delete;
		rollback_session& operator=(const rollback_session&) = delete;
		bool configure(const std::array<ppu_intrp_func_t, 4>& originals, const char* dispatch_failure, bool compiled = false) noexcept;
		ppu_intrp_func_t original(u32 slot) const noexcept
		{
			return m_originals[slot].load();
		}
		void observe(ppu_thread& ppu, u32 pc) noexcept;
		// Journal the owner's timebase reads of tick N and replay them when it re-executes.
		u64 tick_timebase(ppu_thread& ppu, u32 pc, u64 live) noexcept;
		// GPU duration consumed by the game's load monitor, in the same logical clock domain as CPU work.
		u64 gpu_elapsed_time(ppu_thread& ppu, u64 measured) const noexcept;
		// A store that bypasses page protection: captures the armed pages it touches as their faults would.
		void tick_undo_store(ppu_thread& ppu, u64 address, u32 bytes) noexcept;
		// Write-fault capture: a write faulted on an armed page (page = address >> 12).
		bool tick_write_fault(u32 page) noexcept;
		// The throw break rule's probes: the input step's word load and its latch entry, and the cancel
		// scan's entry and exit.
		void throw_break_probe(ppu_thread& ppu, u32 pc) noexcept;
		// A replay or a watched game runs the rule as its recording or stream names it; the refusal, or null.
		const char* configure_throw_break_playback() noexcept;
		// The throw break setting for the live recording at a game or round start, or nothing while the delay is
		// unapplied or a moved press is tracked.
		std::optional<pbd::throw_break::lookahead_setting> throw_break_round_start(bool round) noexcept;
		void tick_pages_remapped(u32 addr, u32 size, bool writable) noexcept;
		void invalidate() noexcept;
		void operator=(thread_state state) noexcept;
		// Ends the run for `reason`; the first end stands.
		void finish(u32 reason) noexcept;

	private:
		friend struct test::held_match_fixture;
		friend struct test::peer_wait_fixture;
		friend struct test::practice_moment_fixture;
		// A diagnostic build's syscall timing reaches the engine from the syscall path.
		friend struct session_runtime::diagnostic_hooks;
		// The run's state, made by configure() and kept until the session ends. Released in reverse: Practice (its store reset
		// first, by the destructor), replay, the watcher, the peer match and its receiver, then the engine and its writer.
		std::unique_ptr<session_runtime::rollback_engine> m_engine;
		std::unique_ptr<session_runtime::peer_match> m_match;
		std::unique_ptr<session_runtime::spectator_state> m_spectator;
		std::unique_ptr<session_runtime::replay_playback> m_playback;
		std::unique_ptr<session_runtime::practice_state> m_practice;
		std::array<std::atomic<ppu_intrp_func_t>, 4> m_originals{};
		std::mutex m_setup_mutex;
		bool m_stopping = false;
		bool m_finalized = false;
		void finalize() noexcept;
		bool write_header() noexcept;
		bool write_status(const char* state, const char* reason) noexcept;
		std::string pad_identity() const;
		std::string initial_state_record() const;
		// The writer thread's view of this session and its end hooks; write_records() runs it.
		session_runtime::record_writer make_record_writer();
		void write_records() noexcept;

		// configure()'s steps. Each throws session_error on a bad switch, which configure() turns into a setup failure. Most
		// read switches from the immutable native configuration.
		void configure_output(const session_runtime::setup_inputs& sources);
		void read_input_history(session_runtime::setup_inputs& sources);
		void validate_dispatch_modes(const std::array<ppu_intrp_func_t, 4>& originals, bool compiled);
		void configure_local_modes();
		void write_setup_headers();
		void start_session_workers(const std::array<ppu_intrp_func_t, 4>& originals);
		void abort_setup();
		void finish_lobby_leave();
		void finish_hud();
		void write_audio_health();
		void write_dummy_health();
		void write_input_policy();
		void send_session_end(u32 reason);
		void restore_session_presentation();
		void configure_watch_channels();
		void configure_spectator(const std::filesystem::path& root);
		void prepare_undo_capture();
		void write_undo_policy();
		bool parse_history_index(const char* name, u32& out, const char* message);
		void configure_input_options();
		void configure_tick_trace();
		void configure_page_set();
		void read_checkpoint_pages(const pbd::env::native_char* checkpoint_pages, bool public_capture);
		void configure_capture_runs();
		void configure_checkpoint_exclusions(bool public_capture);
		void configure_undo_checks();
		void configure_undo_denials();
		void configure_checkpoint_checks();
		void configure_initial_state();
		void configure_replay_modes();
		void configure_session();
		void configure_practice();
		void configure_practice_rewind(const pbd::env::native_char* practice);
		void configure_practice_dummy(const pbd::env::native_char* dummy);
		void configure_practice_memory();
		void configure_peer(const match_bind::configuration* bound = nullptr);
	};
} // namespace pbd
