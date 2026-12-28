#pragma once

#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/match/pbd_search_badge.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"

#include <filesystem>
#include <string>

namespace pbd::session_runtime
{
	// The launcher-to-game menu channel.
	struct game_overlay_state
	{
		// Changed only by its owner; the RSX thread gets a published copy. A claimed controller stays neutral until
		// released.
		bool enabled = false, claim = false, ignore_until_release = false, audio_muted = false;
		std::filesystem::path dir, command;
		pbd::game_overlay::snapshot panel{};
		// The selected= of the newest launcher file, which may differ from the panel's highlight once the player
		// moved it.
		u32 file_selected = 0;
		session_clock::time_point next_poll{};
		// Write time of the newest command file that parsed; an unchanged file is not opened again (see poll_command).
		std::filesystem::file_time_type read_written{};
		bool read_valid = false;
		pbd::game_overlay::event_writer events;
		u16 pad_prev = 0;
		// Buttons the claim saw down that this PC's accepted samples have not yet shown released (pbd::game_overlay::hold_buttons,
		// accept_local_sample). Read only where a peer session accepts local input.
		u16 hold_buttons = 0;
		std::string last_error;
		// search.pbd beside menu.pbd: the matchmaking search badge.
		pbd::search_badge::reader search{};
	};
} // namespace pbd::session_runtime
