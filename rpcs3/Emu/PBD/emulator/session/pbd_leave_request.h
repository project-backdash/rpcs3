#pragma once

#include "Emu/PBD/core/display/pbd_live_stats.h"
#include "Emu/PBD/core/display/pbd_live_stats_publisher.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/session/pbd_session_state.h"

namespace pbd::session_runtime
{
	// Follows Start + Select on a pad the game is not reading and shows the hold in the leave prompt, if there is one. True
	// when the hold ends the session; an ending already decided stays.
	inline bool leave_asked(session_state& session, pbd::live_stats::publisher* prompt, pbd::live_stats::leave_hold& hold, u16 pad,
		session_clock::time_point now = session_clock::now())
	{
		const auto held = hold.read(pad, now);
		if (prompt)
			prompt->leave(held.select, held.ms);
		if (!held.done || session.pending_end != collecting)
			return false;
		session.pending_end = user_stopped;
		return true;
	}
} // namespace pbd::session_runtime
