#pragma once

// The peer link's part of one boundary: this PC's words, the datagrams that carry them and the datagrams received.

#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/peer/pbd_state_comparison.h"

#include <optional>
#include <utility>

namespace pbd::session_runtime
{
	// Carries out what the launcher asks of the route to the other PC, at most every 8 ms.
	void follow_path_commands(peer_state& peer, const pbd::set_channel::channel* lobby);

	// One boundary's view of the peer link (boundary::peer). Its references expire with the boundary call.
	struct peer_session
	{
		rollback_engine& engine;
		peer_match& match;
		lobby_session lobby;

		// A local word is accepted once, before it is sent or run. The value the other PC got never changes afterwards.
		u16 filter_local_sample(u16 raw, u32 source);
		u16 scripted_local(u32 t, u32 boundary);
		u16 entry_value(u32 t, u32 back);
		// Fixes the tick that this boundary's sample feeds (rollback/pbd_phase_input.cpp); row is the boundary's own.
		void assign_phase_delay(u32 index, const update_sample& row, bool lockstep);

		// Sends this boundary's message on the active route, and once more on a route that is still being tried.
		void send(u32 boundary);
		pbd::peer_message::input_message outgoing_message(u32 boundary);
		// The input delay a message names. Lobby sets and per-seat delay (friend rooms too) report this seat's current delay;
		// per-seat delay also reports the deepest rollback this PC saw lately, which the other seat's delay decides.
		u32 announced_delay();
		void append_outgoing_inputs(pbd::peer_message::input_message& m, u32 boundary);
		// The first and last tick whose inputs a message sent now carries. `fixed_ahead`: the phase delay has fixed this PC's
		// inputs up to live_state::assigned_through.
		std::pair<u32, u32> outgoing_ticks(u32 boundary, bool fixed_ahead);
		// This PC's input for tick t as the other PC gets it, or nothing where it is not fixed yet.
		std::optional<u16> outgoing_input(u32 t, u32 boundary, bool fixed_ahead);

		void poll(u32 boundary);
		state_comparison states()
		{
			return {engine.rows, engine.session, engine.checkpoint.capture_directory, match.peer};
		}

		// The end of a wait for the other PC. Time that the link spends on finding a new route does not count.
		u64 pause_credit()
		{
			const auto now = session_us();
			return match.peer.link.recovery.paused(now);
		}
		bool wait_expired(session_clock::time_point from, u64 seconds, u64 initial_credit)
		{
			const auto now = session_us();
			const auto start = session_us(from);
			const auto result = match.peer.link.recovery.timeout(start, now, seconds * 1000000, initial_credit);
			if (result == pbd::peer_recovery::wait_result::recovery_exhausted)
			{
				match.peer.fault = "peer_recovery_timeout";
				return true;
			}
			return result == pbd::peer_recovery::wait_result::deadline;
		}
	};
} // namespace pbd::session_runtime
