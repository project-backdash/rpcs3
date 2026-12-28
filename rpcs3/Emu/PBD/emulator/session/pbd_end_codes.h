#pragma once

#include "Emu/PBD/emulator/session/pbd_session_samples.h"

namespace pbd::session_runtime
{
	const char* reason_text(u32 reason) noexcept;
	// The code a session's end is recorded with (session-ended.json), which a watch's refusal names too: a setup or guard
	// failure by its own name, any other end by its reason.
	const char* end_code(u32 reason, const char* setup_failure, const char* guard_failure) noexcept;
} // namespace pbd::session_runtime
