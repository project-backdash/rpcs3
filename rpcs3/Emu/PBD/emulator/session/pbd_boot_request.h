#pragma once

#include "util/types.hpp"
#include "Emu/PBD/emulator/session/pbd_sound_options.h"

#include <array>

class ppu_thread;
class cpu_thread;

// Takes the title straight to Versus or Practice by calling the title's own routines on the game's main thread. Does nothing
// unless the launch names a mode or, in a diagnostic build, asks for records of the boot.
namespace pbd::boot_request
{
	// The title's routines boot dispatch calls: one stops the title movie, the preference setter sets the rounds, and one
	// requests the mode. Before the first call it also checks the rounds item's callback, which the setter runs.
	inline constexpr u32 movie_stop_routine = 0x9b47c, preference_routine = pbd::sound_options::setter_entry,
						 mode_request_routine = 0x56f20, rounds_callback = 0x1f99bc;
	// Further title code the boot records note: where the title screen's object arrives in r3, a point in the select
	// screen's code, the select wait just after its getter returns, and two points in match_initialize after its reseed.
	inline constexpr u32 title_screen_entry = 0x56258, select_screen_point = 0xafc64;
	inline constexpr std::array<u32, 2> select_wait_returns{0x5b0f0, 0x5b0f8}, match_initialize_points{0x15a9c, 0x15ac4};
	// Points they note only when a run probes them: two in the scene handler, either side of the resource handoff, and
	// one in the battle code.
	inline constexpr std::array<u32, 2> scene_handler_points{0x53ec4, 0x53f70};
	inline constexpr u32 battle_code_point = 0x146d4;

	// Takes the boot a step further. False once it has failed; failure() then names the reason.
	bool event(ppu_thread& ppu, u32 address) noexcept;
	const char* failure() noexcept;
	// Told of memory the game was given and gave back and of threads that ended: how the boot knows the title movie is gone.
	void memory_allocated(cpu_thread& cpu, u32 address, u32 bytes) noexcept;
	void memory_freed(cpu_thread& cpu, u32 address, u32 bytes) noexcept;
	void thread_exited(ppu_thread& ppu) noexcept;
} // namespace pbd::boot_request
