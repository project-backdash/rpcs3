#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"

bool pbd::session_runtime::boundary::wait_exit_gate(u32 s, u32 b, u32 lag)
{
	if (!exit_gate_decided(s, b, lag))
	{
		const auto from = session_clock::now();
		const auto pause_credit = peer_pause_credit();
		auto last_send = from;
		bool held = false;
		const u32 announce = b > 0 ? b - 1 : 0;
		bool emu_stopping = false, left_waiting = false, lobby_ended = false, stop_seen = false;
		auto stop_read = from;
		session_wait_modal waiting{session_wait_leave()};
		peer_send(announce);
		for (;;)
		{
			peer_poll(announce);
			if (lobby_wait_end())
			{
				lobby_ended = true;
				break;
			}
			if (match.peer.fault || exit_gate_decided(s, b, lag))
				break;
			if (pbd_emulation_stopping(ppu))
			{
				emu_stopping = true;
				break;
			}
			if (!held)
			{
				held = true;
				vm::temporary_unlock(ppu);
			}
			if (waiting.poll())
			{
				left_waiting = true;
				break;
			}
			if (stop_file_written(stop_read))
			{
				stop_seen = true;
				break;
			}
			if (session_clock::now() - last_send > std::chrono::milliseconds(10))
			{
				peer_send(announce);
				last_send = session_clock::now();
			}
			if (peer_wait_expired(from, 60, pause_credit))
			{
				if (!match.peer.fault)
					match.peer.fault = "session_exit_gate_timeout";
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		waiting.end();
		if (lobby_ended)
		{
			engine.end_callback();
			return true;
		}
		if (emu_stopping || left_waiting || stop_seen)
		{
			if (emu_stopping)
			{
				pbd_session_log.warning("Emulation stopped at the exit gate of segment %u (boundary %u).", s, b);
				finish(emulation_stopped);
			}
			else if (stop_seen)
			{
				pbd_session_log.warning("Stop seen at the exit gate of segment %u (boundary %u): session ended by the player.", s, b);
				finish(engine.session.pending_end != collecting ? engine.session.pending_end : user_stopped);
			}
			else
				leave_session_wait(b);
			engine.end_callback();
			return true;
		}
		if (match.peer.fault)
		{
			pbd_session_log.error("Guard '%s' failed at the exit gate of segment %u (boundary %u).", match.peer.fault, s, b);
			finish(guard_failed);
			engine.end_callback();
			return true;
		}
	}
	return false;
}

bool pbd::session_runtime::boundary::exit_gate_decided(u32 s, u32 b, u32 lag)
{
	const u32 ready = engine.session.gate.peer_ready_seg[s % 8] == s ? engine.session.gate.peer_ready[s % 8] : 0u;
	return ready != 0 || u64{engine.session.gate.peer_through_seg[s % 8] == s ? engine.session.gate.peer_through[s % 8] : 0u} + lag > b;
}

// This PC holds the screen until the other is ready, bounded like a blocked wait and never renewed by packets; past it
// the session ends rather than opening the gate alone.
bool pbd::session_runtime::boundary::exit_gate_hold_expired(u32 s, u32 b)
{
	auto& gate = engine.session.gate;
	if (!gate.waiting)
	{
		gate.waiting = true;
		gate.waiting_from = session_clock::now();
		gate.waiting_credit = peer_pause_credit();
	}
	if (!peer_wait_expired(gate.waiting_from, 60, gate.waiting_credit))
		return false;
	if (!match.peer.fault)
		match.peer.fault = "session_exit_gate_timeout";
	pbd_session_log.error("Guard '%s' failed holding the exit gate of segment %u (boundary %u).", match.peer.fault, s, b);
	finish(guard_failed);
	engine.end_callback();
	return true;
}
