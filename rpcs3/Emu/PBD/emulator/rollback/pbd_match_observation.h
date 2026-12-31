#pragma once

// What a boundary sees of the match: its scene, its start and end with the digests the two PCs compare, and the phase and
// score that the lobby set and the match recording follow.

#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"

namespace pbd::session_runtime
{
	// The number of the round that is being called and the random word of each fighter with which it begins. False when they
	// cannot be read, or when no match has a round of that number.
	bool read_round_identity(u32& ordinal, std::array<u16, 2>& random);

	struct match_observation : tick_call
	{
		replay_playback& playback;
		practice_state& practice;
		const std::array<be_t<u32>, 2> scene_now;
		const match_pass& match_view;
		bool fight_frame = false; // the set saw a fight at this boundary

		confirmed_rows confirmed() noexcept
		{
			return {engine, match, playback.match_replay};
		}

		// The match's start and end, by the battle scene.
		void follow_scene();
		void record_transition(bool battle);
		void record_stage_digest();
		void record_options_digest();

		// The lobby set; true when it refused what it saw, which ended the session.
		bool observe_set();
		void read_set_battle(pbd::match_recording::observation& observed, pbd::lobby_set::context& context);

		// The recording of a session without a set.
		void observe_recording();
		void read_recording_context();
	};
} // namespace pbd::session_runtime
