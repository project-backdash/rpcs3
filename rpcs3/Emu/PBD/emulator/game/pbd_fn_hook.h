#pragma once

// Guest-function probes and replay skips: at chosen function entries the probe's answer decides whether the routine
// runs. Only the owner PPU is recorded or skipped; object names hash the probe lists.

#include <util/types.hpp>

#include "Emu/PBD/core/session/pbd_stage_sync.h"
#include "Emu/PBD/core/game/pbd_executable_profile.h"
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

	// Virtual precompilation can load another ELF beside the main one. A module's profile decides whether
	// it can emit any of the DR driver's sites, independently of the game that owns the process.
	bool requested() noexcept;
	bool observe_at(const executables::profile* image, u32 address) noexcept;
	bool skippable_at(const executables::profile* image, u32 address) noexcept;
	const std::string& variant() noexcept;
	// The complete compile-time lists, whatever title is loaded: what a run of the supported title emits. The object namer also uses them
	// for a verified virtual ELF, and --pbd-ppu-codegen uses them with no game loaded.
	const std::vector<u32>& configured_observers() noexcept;
	const std::vector<u32>& configured_skippable() noexcept;

	// Called by the main ELF loader for the supported title only, before guest execution or compilation. Invalid
	// configuration stops the launch.
	bool validate_configuration(const std::vector<std::pair<u32, u32>>& code_ranges);
	[[noreturn]] void reject_configuration_launch() noexcept;
	[[noreturn]] void reject_boot_launch(std::string_view reason, int code, const char* description, std::string_view detail = {}) noexcept;
	// Ends the process if this is a game nobody sees yet (held_presentation::standing_by), with the first line of `text`
	// in the record. Returns for any other game.
	void end_hidden_game(std::string_view reason, std::string_view text) noexcept;

	// Run-time side.
	// The generated code calls this at every probe point.
	hook_action event(ppu_thread& ppu, u32 address) noexcept;
	// With PBD_VOICE_CLAIM_LOCK=1, wait for outstanding claims before suspending guest CPUs.
	// A stopped thread never starts a restore.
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
