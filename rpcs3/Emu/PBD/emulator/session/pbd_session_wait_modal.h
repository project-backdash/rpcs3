#pragma once

#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"

namespace pbd::session_runtime
{
	// The "waiting for the other game" modal: after show_after it publishes elapsed time; after leave_after a
	// two-second Circle hold ends the session without reaching a sample.
	struct session_wait_modal
	{
		session_clock::time_point from = session_clock::now(), next_flip{}, next_read{};
		pbd::session_wait::leave_kind kind = pbd::session_wait::leave_kind::none;
		u32 published_seconds = 0;
		pbd::session_wait::leave_read leave_read;
		bool shown = false;

		explicit session_wait_modal(pbd::session_wait::leave_kind leave) : kind(leave) {}
		session_wait_modal(const session_wait_modal&) = delete;
		session_wait_modal& operator=(const session_wait_modal&) = delete;
		~session_wait_modal()
		{
			end();
		}

		// Called on every pass of the wait loop; true when the player took Leave at this read.
		bool poll();
		void end() noexcept;
	};
} // namespace pbd::session_runtime
