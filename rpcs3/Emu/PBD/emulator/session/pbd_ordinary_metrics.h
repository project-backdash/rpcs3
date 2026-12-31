#pragma once
#include "util/types.hpp"
#include "Emu/PBD/core/session/pbd_stall_metrics.h"
class cpu_thread;

// The measurement of one scripted fight outside a session: the host times of each frame, the game's HLE calls and the
// presentations, written as files into the folder PBD_ORDINARY_OUTPUT names. Only a diagnostic build on Windows
// measures; every other build compiles the calls to nothing.
namespace pbd::ordinary_metrics
{
#if defined(PBD_DIAGNOSTIC_BUILD) && defined(_WIN32)
	// Main PPU only: a checkpoint restore rewound the consumer counter; drop frame records of the undone tick.
	void rewind_frames(u32 counter) noexcept;
	bool requested() noexcept;
	bool capture_allowed() noexcept;
	// One HLE call as the ordinary metrics measure it (BIND_FUNC opens one around every bound function).
	struct hle_scope
	{
		u64 begin = 0, cycles = 0;
		const char* name = nullptr;
		hle_scope(cpu_thread& cpu, const char* process_lifetime_function) noexcept;
		~hle_scope();
		hle_scope(const hle_scope&) = delete;
		hle_scope& operator=(const hle_scope&) = delete;
	};
	// One presentation on the renderer thread, which a session's stall trace records too.
	class scope
	{
		pbd::stall_metrics::scope continuous;
		u64 started = 0;
		const char* name;
		u32 kind;

	public:
		scope(u32 kind, const char* name, bool enabled = true) noexcept;
		~scope();
	};
#else
	inline void rewind_frames(u32) noexcept {}
	inline bool requested() noexcept
	{
		return false;
	}
	inline bool capture_allowed() noexcept
	{
		return true;
	}
	struct hle_scope
	{
		hle_scope(cpu_thread&, const char*) noexcept {}
	};
	struct scope
	{
		pbd::stall_metrics::scope continuous;
		scope(u32 kind, const char* name, bool enabled = true) noexcept
			: continuous(name, 0, kind, enabled)
		{
		}
	};
#endif
} // namespace pbd::ordinary_metrics
