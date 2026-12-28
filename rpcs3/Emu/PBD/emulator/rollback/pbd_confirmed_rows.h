#pragma once

// The rows that can no longer change, on their way to the match recording, the lobby and the trace.

#include "Emu/PBD/core/match/pbd_sync_facts.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"

namespace pbd::session_runtime
{
	// One boundary's view of the confirmed rows (boundary::confirmed). Its references expire with the boundary call.
	struct confirmed_rows
	{
		rollback_engine& engine;
		peer_match& match;
		match_replay_state& recording;

		void finish(u32 reason) noexcept
		{
			session_runtime::finish(engine, match, reason);
		}

		// Hands every row below `through` to the recording, the lobby and the trace, then moves the published mark there.
		void publish_through(u32 through);
		void publish_lobby_through(u32 through);

		// The match recording: its events up to `through`, a scene's segment, and the end of a recording that cannot be kept.
		void replay_publish(u32 through);
		void replay_events(const pbd::match_recording::events& rows);
		void replay_segment(u32 boundary);
		void replay_refuse(u32 boundary, const char* reason);
	};

	// What the lobby and the recording keep of a boundary, for a spectator or a replay to compare its own game with.
	pbd::lobby_set::sync_facts sync_facts_at(const tick_rows& rows, u32 menu_hash_mask, u32 boundary);

	// Once per run, for the first mismatch: the failing tick's combat bytes and those of the ticks before it.
	void write_mismatch_bundle(combat_history& history, const std::filesystem::path& directory, s32 failing);
} // namespace pbd::session_runtime
