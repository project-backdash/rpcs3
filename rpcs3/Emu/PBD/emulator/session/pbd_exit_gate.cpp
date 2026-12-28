#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_agreement_wait.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"

bool pbd::session_runtime::segment_agreement::exit_gate(u32 index)
{
	auto& gate = engine.session.gate;
	if (!engine.session.enabled || !gate.enabled || !match.peer.enabled)
		return false;
	bool hold = false;
	if (gate.seg && gate.seg == engine.session.segments.number)
	{
		const u32 s = gate.seg, b = index, lag = gate.lag;
		if (!gate.ready)
			gate.ready = pbd::fn_hook::gate_ready_tick.load();
		gate.through = b; // every test of an index below b has run (the handler of tick b runs after this boundary)

		hold = !gate.opened; // once open, it stays open for its segment
		if (hold && gate.ready && gate.ready - 1 + lag <= b)
		{
			// Open at b only if the other peer was ready at b - lag too. Undecided while its first ready index is unknown and its tests are
			// not yet recorded through b - lag (with lockstep menus and lag > input delay this does not wait in practice).
			if (exit_gate_hold_expired(s, b) || wait_exit_gate(s, b, lag))
				return true;
			const u32 r = gate.peer_ready.known(s) ? gate.peer_ready.slot(s).value : 0u;
			// Widened: the other PC's index near the top of its range must not wrap into an early open on this PC alone.
			if (r && u64{r} - 1 + lag <= b)
			{
				hold = false;
				gate.opened = true;
				const auto text = pbd::json::object_writer{}
				                      .string("type", "session_gate")
				                      .integer("segment", s)
				                      .integer("scene", engine.session.segments.scene)
				                      .integer("local_ready", gate.ready - 1)
				                      .integer("remote_ready", r - 1)
				                      .integer("open", b)
				                      .integer("lag", lag)
				                      .line();
				match.peer.file.write(text.data(), text.size());
			}
		}
	}
	pbd::fn_hook::gate_hold.store(hold ? 1u : 0u);
	return false;
}

bool pbd::session_runtime::segment_agreement::wait_exit_gate(u32 s, u32 b, u32 lag)
{
	if (exit_gate_decided(s, b, lag))
		return false;
	agreement_wait waiting{*this, b > 0 ? b - 1 : 0};
	for (;;)
	{
		waiting.poll();
		if (waiting.lobby_ended() || match.peer.fault || exit_gate_decided(s, b, lag))
			break;
		if (waiting.emulation_stopping() || waiting.left() || waiting.stop_seen())
			break;
		waiting.resend();
		if (waiting.expired(60, "session_exit_gate_timeout"))
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	const std::string place = fmt::format("at the exit gate of segment %u (boundary %u)", s, b);
	if (waiting.close(place, b))
		return true;
	if (match.peer.fault)
	{
		pbd_session_log.error("Guard '%s' failed %s.", match.peer.fault, place);
		finish(guard_failed);
		return true;
	}
	return false;
}

bool pbd::session_runtime::segment_agreement::exit_gate_decided(u32 s, u32 b, u32 lag)
{
	const auto& gate = engine.session.gate;
	const u32 ready = gate.peer_ready.known(s) ? gate.peer_ready.slot(s).value : 0u;
	return ready != 0 || u64{gate.peer_through.known(s) ? gate.peer_through.slot(s).value : 0u} + lag > b;
}

// This PC holds the screen until the other is ready, bounded like a blocked wait and never renewed by packets; past it
// the session ends rather than opening the gate alone.
bool pbd::session_runtime::segment_agreement::exit_gate_hold_expired(u32 s, u32 b)
{
	auto& gate = engine.session.gate;
	if (!gate.waiting)
	{
		gate.waiting = true;
		gate.waiting_from = session_clock::now();
		gate.waiting_credit = peer().pause_credit();
	}
	if (!peer().wait_expired(gate.waiting_from, 60, gate.waiting_credit))
		return false;
	if (!match.peer.fault)
		match.peer.fault = "session_exit_gate_timeout";
	pbd_session_log.error("Guard '%s' failed holding the exit gate of segment %u (boundary %u).", match.peer.fault, s, b);
	finish(guard_failed);
	return true;
}
