#pragma once

// The hold of the game while this PC waits for the other one at the session's start, a segment barrier or the exit gate.

#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/emulator/session/pbd_segment_agreement.h"
#include "Emu/PBD/emulator/session/pbd_session_wait_modal.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"
#include <optional>

namespace pbd::session_runtime
{
	// Each wait's loop asks these steps in its own order, one pass every millisecond. A step that returns true ends the wait.
	struct agreement_wait
	{
		enum class ending : u8
		{
			none, // the other PC arrived, or match.peer.fault names what failed
			emulation_stopped,
			left,
			stopped,
			lobby_ended,
		};

		segment_agreement& agreement;
		const u32 announce; // the boundary that this PC's datagrams name meanwhile
		const session_clock::time_point from = session_clock::now();
		const u64 pause_credit = agreement.peer().pause_credit();
		session_clock::time_point last_send = from;
		// "Waiting for <name>'s game to load..." until the other PC arrives, with Leave after 30 s.
		session_wait_modal modal{agreement.lobby().session_wait_leave()};
		ending ended = ending::none;
		// Until close(): every step here works on the state of this PC and of the link, none on guest memory.
		std::optional<memory_wait> away{std::in_place, agreement.ppu};

		agreement_wait(segment_agreement& view, u32 boundary) : agreement(view), announce(boundary)
		{
			send();
		}

		void send()
		{
			agreement.peer().send(announce);
		}
		void poll()
		{
			agreement.peer().poll(announce);
		}
		bool emulation_stopping()
		{
			return pbd_emulation_stopping(agreement.ppu) && end(ending::emulation_stopped);
		}
		bool left()
		{
			return modal.poll() && end(ending::left);
		}
		bool lobby_ended()
		{
			return agreement.lobby().wait_end() && end(ending::lobby_ended);
		}
		bool stop_seen()
		{
			return agreement.engine.stop_file.written() && end(ending::stopped);
		}
		void resend()
		{
			if (session_clock::now() - last_send <= std::chrono::milliseconds(10))
				return;
			send();
			last_send = session_clock::now();
		}
		bool expired(u64 seconds, const char* guard)
		{
			if (!agreement.peer().wait_expired(from, seconds, pause_credit))
				return false;
			if (!agreement.match.peer.fault)
				agreement.match.peer.fault = guard;
			return true;
		}
		bool end(ending why)
		{
			ended = why;
			return true;
		}

		// Ends the session for what ended the wait. False when the other PC arrived or a guard failed, which the caller names.
		bool close(const std::string& place, u32 boundary);
	};
} // namespace pbd::session_runtime
