#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_agreement_wait.h"

namespace pbd::session_runtime
{
	bool agreement_wait::close(const std::string& place, u32 boundary)
	{
		modal.end();
		away.reset();
		switch (ended)
		{
		case ending::none:
			return false;
		case ending::emulation_stopped:
			pbd_session_log.warning("Emulation stopped %s.", place);
			agreement.finish(emulation_stopped);
			break;
		case ending::left:
			agreement.lobby().leave_session_wait(boundary);
			break;
		case ending::stopped:
			pbd_session_log.warning("Stop seen %s: session ended by the player.", place);
			agreement.finish(agreement.engine.session.pending_end != collecting ? agreement.engine.session.pending_end : user_stopped);
			break;
		case ending::lobby_ended:
			break; // wait_end ended the session
		}
		return true;
	}
} // namespace pbd::session_runtime
