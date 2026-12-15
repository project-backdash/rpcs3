#pragma once
#include "Emu/PBD/platform/windows/pbd_raw_keyboard.h"

#include "Emu/PBD/core/util/pbd_platform.h"
namespace pbd::raw_keyboard
{
	inline platform::availability availability() noexcept
	{
		return platform::query(platform::service::raw_keyboard);
	}
} // namespace pbd::raw_keyboard
