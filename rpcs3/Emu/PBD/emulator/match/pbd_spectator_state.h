#pragma once

// A watcher's state: the channel it follows, its catch-up pace and what it saved to put back at the end.

#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Utilities/File.h"

namespace pbd::session_runtime
{
	// Spectating a lobby game.
	struct spectator_state
	{
		std::unique_ptr<pbd::spectator::local_channel> channel;
		// A standby watcher's channel until the launcher binds it to a set.
		std::optional<std::filesystem::path> standby;
		std::optional<pbd::spectator::frame> frame;
		std::array<u16, 2> expected{};
		bool was_battle = false, intro_seen = false;
		bool saved_frame_limit_disabled = false, saved_skip_draws = false;
		u32 saved_exact_withhold = 0;
		bool fast = false, quiet = false;
		// Whether the frames of a catch-up skip their draw calls now, and when one on screen draws (spectator_session::pace).
		bool skips_draws = false;
		pbd::replay_pacing::watcher_draws draws;
		// The watched game being played, counted from the first one (local_channel::games_begun).
		u32 game = 0;
		fs::file execution_file;
	};
} // namespace pbd::session_runtime
