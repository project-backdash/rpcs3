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
		const session_clock::time_point from;
		const agreement_clock now;
		const u64 pause_credit = agreement.peer().pause_credit();
		// The load may have started long before this boundary's first send.
		session_clock::time_point last_send = now();
		// "Waiting for <name>'s game to load..." until the other PC arrives, with Leave after 30 s.
		session_wait_modal modal{agreement.lobby().session_wait_leave()};
		ending ended = ending::none;
		// The wait works on host state. Reacquire the share for any outstanding local read and again at close().
		std::optional<memory_wait> away{std::in_place, agreement.ppu};

		agreement_wait(segment_agreement& view, u32 boundary, session_clock::time_point start = session_clock::now(),
			agreement_clock clock_now = session_clock::now)
			: agreement(view), announce(boundary), from(start), now(clock_now)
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
			if (now() - last_send <= std::chrono::milliseconds(10))
				return;
			send();
			last_send = now();
		}
		// The packet that settles the wait may be behind the last poll's batch. Check the queue once,
		// then let the ordinary readiness and validation rules decide before committing the timeout.
		template <typename Ready>
		bool expired(pbd::peer_recovery::wait_limit limit, const char* guard, Ready ready, u32 gate_segment = 0)
		{
			const char* timeout = agreement.peer().wait_timeout(from, limit, pause_credit, guard, session_us(now()));
			if (!timeout)
				return false;
			auto& fault = agreement.match.peer.fault;
			if (fault)
				return true;
			agreement.peer().poll_before_timeout(announce, gate_segment);
			if (fault || ready())
				return true;
			if (!fault) // The scene check can itself reject the announcement.
				fault = timeout;
			return true;
		}
		bool end(ending why)
		{
			ended = why;
			return true;
		}

		// Ends the session for what ended the wait. False when the other PC arrived or a guard failed, which the caller names.
		bool close(const char* place, u32 segment, u32 boundary);
	};
} // namespace pbd::session_runtime
