#pragma once

// Where the two PCs of a session agree before either goes on: the session's start, each new segment (a scene change outside
// a fight, or into and out of one) and the end of the load before a battle. A session replayed on one PC passes its start
// and its segments alone.

#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/peer/pbd_peer_session.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"

namespace pbd::session_runtime
{
	using agreement_clock = session_clock::time_point (*)();

	// Where both PCs start a segment, and this PC's wait for the other one.
	struct segment_start
	{
		u32 boundary = 0;
		u64 waited_ns = 0;
	};

	// One fresh boundary's view of the agreement (boundary::segments). Its references expire with the boundary call. A step
	// that returns true has ended the session, and nothing more may run for this boundary.
	struct segment_agreement : session_step
	{
		const std::map<u32, u32>& replay_counters; // the frame counter that each segment of a replayed session started with
		match_replay_state& recording;
		const std::unique_ptr<pbd::spectator::local_channel>& watched;
		ppu_thread& ppu;

		lobby_session lobby() noexcept
		{
			return {engine, match, watched, ppu};
		}
		profile_steps profiles() noexcept
		{
			return {engine.session, engine.direct_match, match.lobby, match.peer.enabled, watched};
		}
		peer_session peer() noexcept
		{
			return {engine, match, lobby()};
		}
		input_readiness readiness() const noexcept
		{
			return {engine, match.peer};
		}
		confirmed_rows confirmed() noexcept
		{
			return {engine, match, recording};
		}

		// The start (pbd_session_start_sync.cpp): menu state from the session seed, then the options digest.
		bool start_sync();
		bool seed_start();
		bool exchange_start_digest();
		bool record_start_digest();
		bool wait_start_digest(u32 announce, session_clock::time_point from = session_clock::now());

		// The barrier (pbd_segment_barrier.cpp): both PCs start segment n at the same boundary.
		bool barrier(const match_pass& view);
		bool replay_segment_change(const std::array<u32, 2>& now_scene);
		bool peer_segment_change(const std::array<u32, 2>& now_scene);
		// A failed local read leaves the previous announcement intact until the barrier can prepare the next one.
		bool prepare_peer_segment(u32 k, u32 scene);
		// The boundary at which both PCs can start segment n, or nothing yet. A segment that can never start sets
		// match.peer.fault.
		std::optional<u32> peer_segment_ready(u32 n, u32 k);
		// Counts the rows before `end` whose words arrived during the wait at boundary k as confirmed, short of the last row, as
		// a boundary does. The other PC resends 16 ticks after the last confirmed one, so a longer gap closes only if that moves.
		void report_arrived_rows(u32 end, u32 k);
		// Waits for that; nothing when the session has ended instead.
		std::optional<segment_start> wait_peer_segment(u32 n, u32 k, session_clock::time_point from = session_clock::now(),
			std::optional<u32> pending_scene = {}, agreement_clock now = session_clock::now);
		bool sync_segment_state(u32 n, u32 k, const std::array<u32, 2>& now_scene);
		// Sets the generator state from the session seed when a seeded session enters a menu scene, and the
		// random-panel characters when it enters character select. False when a write failed.
		bool reseed_menu_scene(u32 segment_n, u32 scene);
		bool seed_generator(u32 seed, bool required);
		bool sync_random_panel(u32 segment_n);
		bool take_segment_digest(u32 segment_n);

		// The exit gate (pbd_exit_gate.cpp), decided at the boundary of the tick whose screen handler runs next.
		bool exit_gate(u32 index);
		void repeat_exit_gate(u32 index);
		bool wait_exit_gate(u32 s, u32 b, u32 lag, session_clock::time_point from = session_clock::now());
		bool exit_gate_decided(u32 s, u32 b, u32 lag);
		bool exit_gate_hold_expired(u32 s, u32 b);
	};
} // namespace pbd::session_runtime
