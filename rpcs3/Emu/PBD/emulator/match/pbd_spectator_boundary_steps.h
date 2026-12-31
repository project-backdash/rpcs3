#pragma once

#include "Emu/PBD/emulator/match/pbd_spectator_session.h"

namespace pbd::session_runtime
{
	struct spectator_boundary_steps : spectator_session
	{
		pbd::spectator::local_channel& channel;
		session_clock::time_point wait_from{};
		u32 wait_game = 0;
		spectator_boundary_steps(spectator_session session, pbd::spectator::local_channel& watched) : spectator_session(session), channel(watched) {}
		bool run(const match_pass& view);
		void terminal(const char* reason);
		bool prepare_channel();
		bool wait_input();
		bool wait_round();
		bool stop_requested();
		void read_pad();
		void wait_poll(u32 polls);
		bool observe_game_end();
		bool check_input_deadline();

		// Whether this game can go on to `next`. A hole is where the players' games aligned, so it is no longer than the jump
		// one of them accepts (peer_segment_ready); a longer one is refused here, never walked frame by frame.
		bool follows(u32 next) const;
		bool apply_frame(const match_pass& view);
		void publish_vs_cards(u32 scene);
	};
} // namespace pbd::session_runtime
