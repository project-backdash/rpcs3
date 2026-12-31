#pragma once

#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/customs/pbd_costume_select.h"

namespace pbd::session_runtime
{
	// One local sample accepted at the boundary: the hidden selection's steering, the leave chord, the masked Start and the
	// claimed menu's neutral word.
	struct local_input_steps
	{
		rollback_engine& engine;
		peer_match& match;
		lobby_session lobby;
		u16 raw;
		const u32 source;
		u16 physical;
		bool selector_runs = false, selector_owns = false, selector_hidden = false;
		pbd::hidden_selection::selection_pass selection{};

		u16 run();
		bool steer_selection();
		void filter_leave_chord(bool settings);
		std::optional<pbd::costume_select::card> sample_costume(bool expired);
		bool sample_selection_timer();
	};
} // namespace pbd::session_runtime
