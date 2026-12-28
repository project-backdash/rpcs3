#pragma once

#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"

namespace pbd::session_runtime
{
	// Closing the game window stops the emulation while the owner may be inside a session wait (a barrier wait can last long
	// enough for RPCS3 to report "PS3 Game/Application Is Unresponsive"). Every long session wait ends when the emulation stops.
	inline bool pbd_emulation_stopping(const ppu_thread& ppu) noexcept
	{
		return !!(ppu.state & (cpu_flag::exit + cpu_flag::req_exit)) || Emu.IsStopped();
	}
} // namespace pbd::session_runtime
