#pragma once

// The peer link's part of one boundary: this PC's words, the datagrams that carry them and the datagrams received.

#include "Emu/PBD/core/display/pbd_live_stats_publisher.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/peer/pbd_state_comparison.h"

#include <optional>
#include <utility>

namespace pbd::session_runtime
{
	// Carries out what the launcher asks of the route to the other PC, at most every 8 ms.
	void follow_path_commands(peer_state& peer, const pbd::set_channel::channel* lobby, pbd::live_stats::publisher* stats);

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
		void assign_phase_delay(u32 index, const update_sample& row, bool lockstep, const match_pass& view = {});

		// Sends this boundary's message on the active route, and once more on a route that is still being tried.
		void send(u32 boundary);
		pbd::peer_message::input_message outgoing_message(u32 boundary);
		// The input delay a message names. Lobby sets and per-seat delay (friend rooms too) report this seat's current delay;
		// per-seat delay also reports the deepest rollback this PC saw lately, which the other seat's delay decides.
		u32 announced_delay();
		set_delay::offer delay_offer(bool game_start);
		void apply_delay_offer(u32 index, set_delay::offer own, u32 other);
		void check_reported_delay(u32 boundary);
		void round_delay(u32 index, bool lockstep, const match_pass& view = {});
		void append_outgoing_inputs(pbd::peer_message::input_message& m, u32 boundary);
		// The first and last tick whose inputs a message sent now carries. `fixed_ahead`: the phase delay has fixed this PC's
		// inputs up to live_state::assigned_through.
		std::pair<u32, u32> outgoing_ticks(u32 boundary, bool fixed_ahead);
		// This PC's input for tick t as the other PC gets it, or nothing where it is not fixed yet.
		std::optional<u16> outgoing_input(u32 t, u32 boundary);

		void poll(u32 boundary);
		void poll_before_timeout(u32 boundary, u32 gate_segment = 0);
		state_comparison states()
		{
			return {engine.rows, engine.session, engine.checkpoint.capture_directory, match.peer};
		}

		// The end of a wait for the other PC. A load and a lost route have separate clocks.
		u64 pause_credit()
		{
			const auto now = session_us();
			return match.peer.link.recovery.paused(now);
		}
		const char* wait_timeout(session_clock::time_point from, pbd::peer_recovery::wait_limit limit, u64 initial_credit, const char* deadline,
			u64 now = session_us())
		{
			const auto start = session_us(from);
			const auto& link = match.peer.link;
			const bool heard = limit.load_us && link.watched_valid_us.load(std::memory_order_acquire);
			const auto result = link.recovery.timeout(start, now, limit, initial_credit, heard);
			if (result == pbd::peer_recovery::wait_result::recovery_exhausted)
				return "peer_recovery_timeout";
			return result == pbd::peer_recovery::wait_result::deadline ? deadline : nullptr;
		}
	};
} // namespace pbd::session_runtime
