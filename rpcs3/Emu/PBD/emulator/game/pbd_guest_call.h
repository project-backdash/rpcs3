#pragma once

#include "util/types.hpp"

#include <functional>
#include <optional>

class ppu_thread;

// Calls into the title's own routines, made on the game's main thread between two of its instructions. Afterwards the
// thread is as the game left it: registers, bookkeeping and the stack below the caller. Asynchronous control flags stay
// live. The caller answers for the moment and for the code: the main thread stands where the game could make the call
// itself, and the routine has the expected digest (pbd_guest_code.h).
namespace pbd::guest_call
{
	// What the routine takes in registers; one that takes no float leaves f1 out.
	struct arguments
	{
		u32 r3 = 0, r4 = 0;
		std::optional<f64> f1;
	};

	struct result
	{
		const char* refusal = nullptr; // why the call failed; null when it did not
		bool thread_restored = true;   // when false the game's thread cannot go on safely
		// What the routine returned.
		u32 r3 = 0;
		f64 f1 = 0;

		bool done() const noexcept
		{
			return !refusal;
		}
	};

	// Runs the routine at `entry` until it returns. `prepare` writes what the routine reads from memory; it runs once the
	// thread is saved, so a call refused for its stack has changed nothing in the game.
	result call(ppu_thread& ppu, u32 entry, const arguments& given, const std::function<bool()>& prepare = {});

	// The address of block_bytes on the thread's stack for an argument passed by address; `prepare` fills them.
	inline constexpr u32 block_bytes = 0x80;
	u32 argument_block(const ppu_thread& ppu) noexcept;

	// Whether this host thread is in such a call. Code the routine reaches asks, so that it does not take the call for the
	// game's own frame.
	bool active() noexcept;
} // namespace pbd::guest_call
