#pragma once

// A boundary of a session with another PC: this PC's inputs go out and the other's come in, the game waits where it must, and
// the first row that ran with a wrong prediction is found.

#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_call.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/peer/pbd_peer_session.h"
#include "Emu/PBD/emulator/session/pbd_session_wait_modal.h"

namespace pbd::session_runtime
{
	struct tick_dispatch;

	// How the two PCs keep their boundaries level: docs/design/netcode-time-sync.md. An error is in ticks and positive on the
	// PC that is ahead; a gap is in boundaries.
	namespace time_sync
	{
		// The opening: the PC that is ahead waits for two vertical blanks, because the game's banked semaphore can absorb one.
		inline constexpr double align_error = 0.6;
		inline constexpr u32 align_wait_us = 33'334, align_first = 8, align_gap = 16;
		// Later: nothing before this boundary of the session.
		inline constexpr u32 adjust_first = 16;
		// In a fight a PC this far behind takes one extra frame at once.
		inline constexpr double catch_up_error = -0.8;
		inline constexpr u32 catch_up_gap = 16;
		// Otherwise both move their vertical blanks by a share of the error, 0.3 tick at most.
		inline constexpr double level_error = 0.12, shift_share = 0.4, largest_shifted_error = 0.75;
		inline constexpr u32 shift_gap = 45, level_gap = 15;
	} // namespace time_sync
	// The short wait for the other PC's word before a boundary predicts it.
	namespace fresh_input
	{
		inline constexpr u64 arrival_slack_us = 3000; // how much later than its expected time a datagram may come
		inline constexpr double behind_error = -0.3;  // a PC that far behind needs the frame time to catch up
	} // namespace fresh_input
	// How often a hold for the other PC sends again.
	namespace peer_hold
	{
		inline constexpr u32 resend_ms = 10;
	} // namespace peer_hold

	struct peer_boundary_steps : tick_call
	{
		const match_pass& match_view;
		peer_session peer;
		confirmed_rows confirmed;
		const bool replay_vblank;
		bool& roll_trigger; // set where a correction must run
		bool lockstep = false, wait_counted = false, held = false, ahead_reported = false;
		bool stop_seen = false, emu_stopping = false, left_waiting = false, lobby_ended = false;
		const char* hold_timeout = nullptr;
		u32 ahead0 = 0;
		u64 pause_credit = 0;
		double one_way_us = -1.0, sync_error = 0.0;
		session_clock::time_point hold_from{}, align_until{}, last_send{};
		peer_boundary_steps(tick_dispatch& call, bool& trigger);

		// True when the session ended here.
		bool run();

		// The opening's input delay, and how far this PC runs ahead of the other one (pbd_peer_timing.cpp).
		bool auto_input_delay();
		// A session that loads through its opening can run this far without hearing role 0's delay. From here it waits for
		// it like for any input: every message role 0 sends from its own decision on carries the delay.
		static constexpr u32 opening_delay_due = 600;
		bool awaits_opening_delay() const;
		void decide_input_delay();
		void apply_input_delay();
		void sync_timing();
		void record_advantage(double advantage);
		void adjust_timeline(bool error_valid, double error);
		void take_catch_up_frame(double error);
		void shift_frames(double error);
		void align_opening();

		// The wait for the other PC's inputs, and how it ended.
		void wait_inputs();
		u32 prediction_limit();
		void observe_prediction(u32 u);
		bool wait_for_fresh_input();
		bool hold_and_poll(session_wait_modal& waiting);
		bool finish_peer_hold();

		// The words that arrived, against the rows that ran without them.
		void check_locked_lead();
		bool resolve_peer_inputs();
		bool check_confirmed_hashes();
	};
} // namespace pbd::session_runtime
