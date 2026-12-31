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
		std::chrono::seconds leave_after = pbd::session_wait::leave_after;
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

		// Leave opens once the wait has lasted `after`. A wait that is short of it again withdraws the offer and any hold with it.
		void open_leave_after(std::chrono::seconds after) noexcept;
		// A hidden input wait can cancel a carried press, but only a visible wait can take Leave.
		bool poll(bool visible = true);
		void end() noexcept;
	};
} // namespace pbd::session_runtime
