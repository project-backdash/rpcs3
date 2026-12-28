#pragma once

// Guest-function probes and replay skips: at chosen function entries the probe's answer decides whether the routine
// runs. Only the owner PPU is recorded or skipped; object names hash the probe lists.

#include <util/types.hpp>

#include "Emu/PBD/core/session/pbd_stage_sync.h"
#include "Emu/PBD/emulator/game/pbd_function_hook_game.h"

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

	// Called by the main ELF loader for the supported title only, before guest execution or compilation. Invalid
	// configuration stops the launch.
	bool validate_configuration(const std::vector<std::pair<u32, u32>>& code_ranges);
	[[noreturn]] void reject_configuration_launch() noexcept;
	[[noreturn]] void reject_boot_launch(std::string_view reason, int code, const char* description) noexcept;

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

	void note_boundary(u32 tick, bool replay) noexcept;

	// Written after all emulation threads have joined, next to the session's other records.
	void write_report(const std::filesystem::path& directory) noexcept;
} // namespace pbd::fn_hook

// Generated-code ABI: 0 continues execution, 1 skips the function, and 2 contains a fatal fault.
extern "C" u32 ppu_pbd_fn_observe(ppu_thread* ppu, u32 address) noexcept;
