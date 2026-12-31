#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_agreement_wait.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"

namespace
{
	pbd::exit_gate_rule::screen result_screen()
	{
		return pbd::exit_gate_rule::look([](u32 address, void* data, u32 size)
			{
				return pbd::guest_memory::access(address, data, size, false);
			});
	}
} // namespace

// A tick that runs again gets the result screen's answer both PCs agreed on for its index.
void pbd::session_runtime::segment_agreement::repeat_exit_gate(u32 index)
{
	const auto& gate = engine.session.gate;
	if (match.peer.enabled && gate.rounds)
		pbd::fn_hook::gate_hold.store(gate.round.held(index, gate.seg, result_screen()) ? 1u : 0u);
}

bool pbd::session_runtime::segment_agreement::exit_gate(u32 index)
{
	auto& gate = engine.session.gate;
	if (!engine.session.enabled || !gate.enabled || !match.peer.enabled)
		return false;
	bool hold = false;
	if (gate.seg && gate.seg == engine.session.segments.number)
	{
		const u32 s = gate.seg, b = index, lag = gate.lag;
		bool gated = true;
		if (gate.rounds)
		{
			gated = gate.round.watch(b, s, result_screen(), gate.ready, gate.opened, gate.waiting);
		}
		else if (!gate.ready)
			gate.ready = pbd::fn_hook::gate_ready_tick.load();
		gate.through = b; // every test of an index below b has run (the handler of tick b runs after this boundary)

		hold = gated && !gate.opened; // once open, it stays open for its screen
		if (hold && pbd::exit_gate_rule::due(gate.ready, b, lag))
		{
			// Open at b only if the other peer was ready at b - lag too. Undecided while its first ready index is unknown and its tests are
			// not yet recorded through b - lag (with lockstep menus and lag > input delay this does not wait in practice).
			// A wait for the next test is part of this same load. It cannot start another two minutes.
			if (exit_gate_hold_expired(s, b) || wait_exit_gate(s, b, lag, gate.waiting_from))
				return true;
			const u32 r = gate.peer_ready_at(s);
			if (pbd::exit_gate_rule::due(r, b, lag))
			{
				hold = false;
				gate.opened = true;
				if (gate.rounds)
					gate.round.open(b);
				gate.waiting = false;
				match.peer.file.write_line([&]
					{
						return pbd::json::object_writer{}
					        .string("type", "session_gate")
					        .integer("segment", s)
					        .integer("scene", engine.session.segments.scene)
					        .integer("local_ready", gate.ready - 1)
					        .integer("remote_ready", r - 1)
					        .integer("open", b)
					        .integer("lag", lag)
					        .line();
					});
			}
		}
	}
	pbd::fn_hook::gate_hold.store(hold ? 1u : 0u);
	return false;
}

bool pbd::session_runtime::segment_agreement::wait_exit_gate(u32 s, u32 b, u32 lag, session_clock::time_point from)
{
	if (exit_gate_decided(s, b, lag))
		return false;
	agreement_wait waiting{*this, b > 0 ? b - 1 : 0, from};
	// A PC whose load runs one tick at a time restarts each wait, but not the panel's clock (as peer_boundary_steps::wait_inputs).
	auto& stall = engine.session.gate.stall;
	const auto held_from = waiting.modal.from;
	waiting.modal.from = held_from - stall.enter(b);
	waiting.modal.leave_read = stall.leave;
	const auto left = [&]
	{
		const auto now = session_clock::now();
		const auto frame = now - held_from;
		const bool shown = frame >= pbd::session_wait::show_after || stall.shows(frame, now - waiting.modal.from);
		return (shown || waiting.modal.leave_read.held_from) && waiting.modal.poll(shown) && waiting.end(agreement_wait::ending::left);
	};
	for (;;)
	{
		waiting.poll();
		if (waiting.lobby_ended() || match.peer.fault || exit_gate_decided(s, b, lag))
			break;
		if (waiting.emulation_stopping() || left() || waiting.stop_seen())
			break;
		waiting.resend();
		if (waiting.expired(peer_recovery::exit_gate, "session_exit_gate_timeout", [&]
				{
					return exit_gate_decided(s, b, lag);
				},
				s))
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	stall.add(session_clock::now() - held_from,
		waiting.modal.next_read == session_clock::time_point{} ? pbd::session_wait::leave_read{} : waiting.modal.leave_read);
	if (waiting.close("exit gate", s, b))
		return true;
	if (match.peer.fault)
	{
		pbd_session_log.error("Guard '%s' failed at the exit gate of segment %u (boundary %u).", match.peer.fault, s, b);
		end_at_guard(match.peer.fault);
		return true;
	}
	return false;
}

bool pbd::session_runtime::segment_agreement::exit_gate_decided(u32 s, u32 b, u32 lag)
{
	const auto& gate = engine.session.gate;
	return pbd::exit_gate_rule::decided(gate.peer_ready_at(s), gate.peer_through.known(s) ? gate.peer_through.slot(s).value : 0u, b, lag);
}

// Only missing readiness can expire. Catching up to a ready peer and running the remaining lag are local.
// Progress packets without a ready index do not renew the wait.
bool pbd::session_runtime::segment_agreement::exit_gate_hold_expired(u32 s, u32 b)
{
	auto& gate = engine.session.gate;
	// This gate runs before the tick's input poll. A ready message may already be in the receive queue
	// after a long pause. Check the backlog before deciding expiry.
	constexpr auto limit = peer_recovery::exit_gate;
	if (gate.waiting && !gate.peer_ready_at(s) && session_clock::now() - gate.waiting_from >= std::chrono::microseconds(limit.unheard_us))
		peer().poll_before_timeout(b > 0 ? b - 1 : 0, s);
	const u32 ready = gate.peer_ready_at(s);
	// Loading frames are neutral. The peer can already have run the ready test ahead of us.
	// Require its progress to cover that test and keep a distant or overflowing index on the lease.
	const bool tested_ahead = gate.peer_through.known(s) && ready <= gate.peer_through.slot(s).value &&
	                          ready <= u64{b} + peer_state::confirmation_state::pending_hash_window &&
	                          u64{ready} + gate.lag <= engine.rows.extent();
	if (!match.peer.fault && ready && (ready - 1 <= b || tested_ahead))
	{
		gate.waiting = false;
		return false;
	}
	if (!gate.waiting)
	{
		gate.waiting = true;
		gate.waiting_from = session_clock::now();
		gate.waiting_credit = peer().pause_credit();
	}
	if (!match.peer.fault)
		match.peer.fault = peer().wait_timeout(gate.waiting_from, limit, gate.waiting_credit, "session_exit_gate_timeout");
	if (!match.peer.fault)
		return false;
	pbd_session_log.error("Guard '%s' failed holding the exit gate of segment %u (boundary %u).", match.peer.fault, s, b);
	end_at_guard(match.peer.fault);
	return true;
}
