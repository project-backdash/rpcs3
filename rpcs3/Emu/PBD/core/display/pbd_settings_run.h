#pragma once

#include "Emu/PBD/core/display/pbd_held_presentation.h"

#include "Emu/PBD/core/peer/pbd_set_delay.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"

#include <string_view>

// Which kind of run this game is to the in-game Settings menu, and whether the menu exists in it.
namespace pbd::settings_menu
{
	// What this game is, as far as the menu is concerned.
	enum class run_kind
	{
		online_set,
		offline,
		practice,
		spectating,
		replay
	};
	std::string_view run_text(run_kind run) noexcept;

	// An online set, a game held ready for one, Practice, a replay (recorded inputs, or a replay game file), spectating or
	// offline play.
	inline bool available()
	{
		namespace mode = pbd::session_mode;
		return mode::has_peer_role() || mode::lobby_set() || mode::match_standby() || mode::practice_rewind() ||
		       mode::session_replay() || mode::replay_game() || mode::spectator() || mode::offline_play();
	}

	// Whether the menu can open now. A held game has it from its start, but opens it only during a set. It boots without
	// the set's switches, so the game's delay board tells whether one runs.
	inline bool offered()
	{
		namespace mode = pbd::session_mode;
		return available() && (!mode::match_standby() || held_presentation::output().watching() || pbd::set_delay::load().available);
	}

	run_kind this_run();
} // namespace pbd::settings_menu
