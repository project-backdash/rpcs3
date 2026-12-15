#include "stdafx.h"
#include "pbd_replay_boot.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "pbd_replay_standby.h"
#include "Emu/Cell/timers.hpp"

namespace
{
	// Consecutive VS select boundaries seen by the replay of this session generation.
	struct select_hold
	{
		u64 generation = ~0ull;
		u32 boundaries = 0;
	} g_select_hold;
} // namespace

bool pbd::session_runtime::boundary::wait_for_replay_boot()
{
	const bool held_checkpoint = pbd::replay_standby::requested();
	if ((!engine.direct_match.enabled() && !held_checkpoint) || engine.session.start_synced)
		return false;
	if (pc != pcs[0])
	{
		engine.in_callback.store(false);
		return true;
	}
	// A held replay starts at the loaded checkpoint before it has a file. Its input counters must be captured here,
	// just as for the fresh replay below; configure_local_modes defers these checks for both replay launch modes.
	if (!held_checkpoint)
	{
		pbd::replay_boot::observation observed;
		observed.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(session_clock::now() - engine.origin).count();
		observed.readable = read_word(pbd::supported_game::game_mode_address, observed.mode) &&
		                    read_word(pbd::supported_game::scene_address, observed.scene) &&
		                    read_word(pbd::supported_game::subscene_address, observed.subscene);
		if (const auto reason = pbd::replay_boot::refusal(observed))
		{
			pbd_session_log.error("Fresh replay start refused: %s", reason);
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
		if (!pbd::replay_boot::ready(observed))
		{
			g_select_hold.boundaries = 0;
			engine.in_callback.store(false);
			return true;
		}
		if (g_select_hold.generation != engine.generation)
			g_select_hold = {engine.generation, 0};
		if (++g_select_hold.boundaries < pbd::replay_boot::select_hold_boundaries)
		{
			engine.in_callback.store(false);
			return true;
		}
		pbd_session_log.notice("Fresh replay start: VS select held for %u boundaries after %u ms", g_select_hold.boundaries,
			observed.elapsed_ms);
		// A fresh boot has no battle clock anchor; the replay's guest time starts here at VS select.
		if (engine.battle_clock.enabled && !engine.battle_clock.anchor_set)
		{
			engine.battle_clock.anchor = get_timebased_time();
			engine.battle_clock.anchor_set = true;
			engine.battle_clock.early_read = false;
		}
	}
	try
	{
		// ELF initialization observed the title's initial memory. Bind the host checks to this loaded or fresh select;
		// no recorded input or guest counter is written while reaching it.
		check_start_state(engine);
		return false;
	}
	catch (const session_error& error)
	{
		pbd_session_log.error("Fresh replay start refused: %s", error.message);
		finish(guard_failed);
		engine.in_callback.store(false);
		return true;
	}
	catch (...)
	{
		pbd_session_log.error("Fresh replay start refused: replay_start_exception");
		finish(guard_failed);
		engine.in_callback.store(false);
		return true;
	}
}
