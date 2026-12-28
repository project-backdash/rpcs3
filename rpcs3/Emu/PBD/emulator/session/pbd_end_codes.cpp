#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_end_codes.h"

namespace pbd::session_runtime
{
	const char* reason_text(u32 reason) noexcept
	{
		switch (reason)
		{
		case update_limit: return "update_limit";
		case output_failed: return "output_failed";
		case guard_failed: return "guard_failed";
		case setup_failed: return "setup_failed";
		case hook_invalidated: return "hook_invalidated";
		case user_stopped: return "user_stopped";
		case match_ended: return "match_ended";
		case left_vs_mode: return "left_vs_mode";
		case takeover_relaunch: return "takeover_relaunch";
		case lobby_set_ended: return "lobby_set_ended";
		default: return "emulation_stopped";
		}
	}

	const char* end_code(u32 reason, const char* setup_failure, const char* guard_failure) noexcept
	{
		if (reason == setup_failed && setup_failure)
			return setup_failure;
		if (reason == guard_failed && guard_failure)
			return guard_failure;
		return reason_text(reason);
	}
} // namespace pbd::session_runtime
