#pragma once
#include "Emu/PBD/platform/windows/pbd_audio_session_identity.h"

#include "Emu/PBD/core/util/pbd_platform.h"
namespace pbd::audio_session
{
	inline platform::availability availability() noexcept
	{
		return platform::query(platform::service::audio_identity);
	}
} // namespace pbd::audio_session
