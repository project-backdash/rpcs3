#pragma once

// A watcher's part of one boundary: a standby's bind and its end, the clean start, the confirmed frame it applies and the
// catch-up pace.

#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/session/pbd_end_codes.h"

#include <utility>

namespace pbd::session_runtime
{
	// One boundary's view of the watch (boundary::watcher). Its references expire with the boundary call.
	struct spectator_session
	{
		rollback_engine& engine;
		peer_match& match;
		replay_playback& playback;
		practice_state& practice;
		spectator_state& spectator;
		ppu_thread& ppu;

		void finish(u32 reason) noexcept
		{
			session_runtime::finish(engine, match, reason);
		}

		profile_steps profiles() noexcept
		{
			return {engine.session, engine.direct_match, match.lobby, match.peer.enabled, spectator.channel};
		}

		// Both return true when the watch ended at this boundary. hold_standby is a held game's first boundary, which waits for
		// the launcher's word on what the game shall show.
		bool hold_standby();
		bool run_boundary();
		void watch_live_set();
		bool start_clean();
		void pace(bool fast, bool covered);
		// The run's first end and the code its record names.
		std::pair<u32, const char*> ending() const
		{
			const u32 first = engine.reason.load();
			return {first, first == collecting ? "emulation_stopped" : end_code(first, engine.setup_failure, engine.guard_failure.load())};
		}
	};
} // namespace pbd::session_runtime
