#pragma once

#include "Emu/Cell/PPUInterpreter.h"
#include "Emu/PBD/emulator/input/pbd_pad_words.h"
#include "Emu/PBD/emulator/rollback/pbd_session_hooks.h"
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
#include <vector>

namespace pbd::session_runtime
{
	struct rollback_engine;
	struct peer_match;
	struct replay_playback;
	struct practice_state;
	struct spectator_state;
	struct setup_inputs;
	struct record_writer;
	struct diagnostic_hooks;
} // namespace pbd::session_runtime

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

namespace pbd
{
	namespace test
	{
		struct held_match_fixture;
		struct session_fixture;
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
		// The guest addresses the session hooks: the frame boundary, the load and the return of a port's input word, and
		// the end of the tick. pcs holds them in callback slot order.
		static constexpr u32 boundary_pc = pbd::supported_game::boundary_pc, input_load_pc = pbd::supported_game::input_load,
							 input_return_pc = pbd::supported_game::input_return, tick_complete_pc = pbd::supported_game::tick_complete;
		static constexpr std::array<u32, 4> pcs{boundary_pc, input_load_pc, input_return_pc, tick_complete_pc};
		// The translator reads its own module. Live callbacks read the same span from guest memory.
		template <typename Read>
		static bool slot_word_matches(int slot, Read read) noexcept
		{
			using watch = code_digest::remembered_word<4>;
			static thread_local constinit std::array<watch, pcs.size()> watches{
				{watch{code_digest::parse("63a2dd22650f12429a205f4d6894e7411620e428567b72e4f390db73b253bd30")},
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
		// What the main thread's read of its clock at `pc` answers: the battle clock's time, or `live` without that clock. In a
		// diagnostic build's round trip a repeated tick reads the values of its first run again.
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
		// observe()'s two parts: the boundary itself, then an ended session holds the main thread here until the host shuts
		// down, because it never returns to local play.
		void run_boundary(ppu_thread& ppu, u32 pc) noexcept;
		void park_after_end(ppu_thread& ppu) noexcept;

		friend struct test::held_match_fixture;
		friend struct test::session_fixture;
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
		// What the set-up found and wrote, for the records' header and the session's status files.
		std::optional<bool> m_start_state_usable;
		bool m_setup_validated = false, m_header_attempted = false, m_header_written = false;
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
		void initialize_pacing();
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
		void prepare_undo_capture(long host_page_bytes);
		void write_undo_policy();
		void configure_input_options();
		void configure_tick_session();
		void configure_tick_trace(const pbd::env::native_char* path);
		void configure_page_set();
		void configure_compiled_pages();
		void configure_probe_pages(const pbd::env::native_char* path);
		void start_checkpoint_pages(std::vector<u32> pages);
		void configure_checkpoint_exclusions(bool public_capture);
		void configure_undo_checks();
		void configure_undo_denials();
		void configure_checkpoint_checks();
		void configure_initial_state();
		void configure_replay_modes();
		void configure_session();
		void configure_practice();
		void configure_practice_fight(const pbd::env::native_char* practice);
		void configure_practice_dummy(const pbd::env::native_char* dummy);
		void configure_practice_memory();
	};
} // namespace pbd

namespace pbd::session_runtime
{
	// The input slots the session hooks, by name and in slot order, and its history capacity, for every mode's code.
	inline constexpr u32 boundary_pc = rollback_session::boundary_pc, input_load_pc = rollback_session::input_load_pc,
						 input_return_pc = rollback_session::input_return_pc, tick_complete_pc = rollback_session::tick_complete_pc;
	inline constexpr const std::array<u32, 4>& pcs = rollback_session::pcs;
	inline constexpr u32 max_updates = rollback_session::max_updates;
} // namespace pbd::session_runtime
