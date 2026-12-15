#pragma once

// Guest-function probes and replay skips: at chosen function entries the probe's answer decides whether the routine
// runs. Only the owner PPU is recorded or skipped; object names hash the probe lists.

#include <util/types.hpp>

#include "Emu/PBD/core/session/pbd_stage_sync.h"

#include <atomic>
#include <map>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

class ppu_thread;

namespace pbd::fn_hook
{
	enum class hook_action : u32
	{
		continue_guest = 0,
		skip = 1,
		fatal = 2,
	};

	// Compile-time side (read once per process, before the first PPU module is compiled). observe_at, skippable_at and the
	// emitted lists answer false or empty unless the loaded title is the supported one, so other titles get no probe sites.
	bool requested() noexcept;                            // any compile-time list non-empty
	bool observe_at(u32 address) noexcept;                // emit the probe call here
	bool skippable_at(u32 address) noexcept;              // emit the probe call and the skip path here
	const std::string& variant() noexcept;                // tag of the complete lists ("" when not requested)
	const std::vector<u32>& emitted_observers() noexcept; // sorted
	const std::vector<u32>& emitted_skippable() noexcept; // sorted, never also a probe
	// The complete compile-time lists, whatever title is loaded: what a run of the supported title emits. Only the
	// --pbd-ppu-codegen identity reads them; it is asked with no title loaded.
	const std::vector<u32>& configured_observers() noexcept;
	const std::vector<u32>& configured_skippable() noexcept;
	// The immutable setting used by the runtime probe, not a second environment declaration.
	bool keyed_draws_enabled() noexcept;

	// Called by the main ELF loader for the supported title only, before guest execution or compilation. Invalid
	// configuration stops the launch.
	bool validate_configuration(const std::vector<std::pair<u32, u32>>& code_ranges);
	[[noreturn]] void reject_configuration_launch() noexcept;
	[[noreturn]] void reject_boot_launch(std::string_view reason, int code, const char* description) noexcept;
	// A checkpoint holds raw HLE slot addresses, so it loads only on a build with the same slot table: given the digest of
	// every slot key it was made with (PBD_HLE_ORDER_EXPECT), any other build refuses the boot (exit 79).
	void check_hle_slot_digest(u64 digest);

	// Run-time side.
	// The generated code calls this at every probe point.
	hook_action event(ppu_thread& ppu, u32 address) noexcept;
	// Off unless PBD_VOICE_CLAIM_LOCK=1: acquired before suspending guest CPUs; a timeout is a counted fault that ends
	// emulation without saving.
	bool voice_restore_begin(ppu_thread& ppu) noexcept;
	void voice_restore_end() noexcept;
	// Snapshot before reading the ring's guest pages; inspect while the exclusive restore lease is held.
	u64 voice_checkpoint_token() noexcept;
	bool voice_restore_history_ok(u64 token, u32 target, u32 from) noexcept;
	bool voice_boundary_ok() noexcept;
	// The counts this run's stage reseeds are numbered by.
	pbd::stage_sync::epoch reseed_epoch() noexcept;
	// Bind an admitted live set before its held boundary 0 resumes. No guest state is written here.
	bool bind_match_seed(u32 seed) noexcept;
	// After all guest threads join, clear per-game probe, seed, gate, voice-lease and rank state for a resident restart.
	// Process settings stay; allocation failure returns false and forbids the next boot.
	bool reset_for_next_game() noexcept;
	// The same counts as the pair a takeover keeps and compares: match reseeds, then out-of-battle mob batches.
	inline std::pair<u32, u32> takeover_counters() noexcept
	{
		const auto epoch = reseed_epoch();
		return {epoch.match_seeds, epoch.mobs.count()};
	}
	// Apply the independently recorded game's logical seed epoch at a fresh owner boundary, before its stage load.
	bool begin_direct_match_epoch(ppu_thread& owner, u32 seed, u32 prior_matches) noexcept;
	// Local input steering for diagnostic builds (PBD_TEST_STEER_STAGE); player builds return `raw`. Observes the selection
	// work; never writes guest state.
#ifdef PBD_DIAGNOSTIC_BUILD
	u16 steer_stage_sample(u32 role, u32 tick, u16 raw) noexcept;
#else
	inline u16 steer_stage_sample(u32, u32, u16 raw) noexcept
	{
		return raw;
	}
#endif

	// The session publishes the boundary it is in and whether this is a re-execution, so events can be attributed.
	inline std::atomic<u32> current_tick{0};
	inline std::atomic<u32> current_pass{0}; // 0 = live, 1 = re-executed
	// Session exit gate (session storage::session_exit_gate): the first tick + 1 at which the gated screen's last readiness test found its slot
	// ready (0 = not yet; the session resets it at the screen's first frame), and whether the session holds that test failing in this tick.
	inline std::atomic<u32> gate_ready_tick{0};
	inline std::atomic<u32> gate_hold{0};
	// Watcher resource readiness: 0 = ordinary guest, 1 = retain scene 1, 2 = finish native loading for scene 2.
	inline std::atomic<u32> spectator_vs_init_gate{0};
	// Rematch's final scene-1 resource predicate shares the peers' existing loading exit gate.
	inline std::atomic<bool> rematch_vs_init_gate{false};
	// Stage sync: the mob controllers initialised outside the battle since the last match start (each controller's
	// address, in creation order). Owner PPU thread only (the probes and the session both run on it); the session digests and clears it at match start.
	inline std::vector<u32> stage_controllers;
	// Draw diagnostics for diagnostic builds: between a menu barrier and the match-start reseed, counts each generator
	// draw per caller with a digest of its starting state.
	inline std::atomic<u32> draw_statistics_active{1};
	// Keyed draws (PBD_SESSION_KEYED_DRAWS=1): in the same window every owner rand() returns a value keyed by seed,
	// segment, caller and that caller's count.
	inline std::atomic<u32> keyed_segment{0};
	inline std::map<u32, u32> keyed_counts;
	// Keyed-draw check: libc rand() calls of the owner thread inside the keyed window during a RE-EXECUTED frame.
	// Lockstep menus should keep this at 0; anything else is reported loudly (the keyed state would not be reproduced by the live pass).
	inline std::atomic<u64> keyed_in_replay{0};
	// Guest sys_ppu_thread_detach attempts, including failed calls; cleared on resident game reset. Caller and target identify the thread
	// lifetime being changed; this count alone does not establish a voice fault or a session termination.
	inline std::atomic<u32> thread_detaches{0};
	inline std::map<std::pair<u32, u32>, std::pair<u32, u64>> draw_statistics;
	void note_boundary(u32 tick, bool replay) noexcept;

	// Written after all emulation threads have joined, next to the session's other records.
	void write_report(const std::filesystem::path& directory) noexcept;
} // namespace pbd::fn_hook

// Generated-code ABI: 0 continues execution, 1 skips the function, and 2 contains a fatal fault.
extern "C" u32 ppu_pbd_fn_observe(ppu_thread* ppu, u32 address) noexcept;
