#pragma once

#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/System.h"

// The loader selects the revision before laying out memory. Native readers must also wait until RPCS3 has
// mapped the image and published its executable hash, as they did before profile selection.
namespace pbd::supported_executable
{
	inline bool running() noexcept
	{
		const auto* profile = supported_title::loaded();
		return executables::native_driver(profile) && Emu.GetExecutableHash() == profile->ppu_hash;
	}
} // namespace pbd::supported_executable
