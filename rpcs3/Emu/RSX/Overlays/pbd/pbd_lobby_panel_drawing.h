#pragma once

// The launcher's lobby panels over the held game, and the loading cover, in the Ranked notices' look (pbd_set_notices.h,
// pbd_notice_drawing.h): no box. Between games and at Set complete the game's HUD comes back as the score: each player's name
// band and plate where the life bars were, the set's score at the top, the game's stake word under a threatened plate; the
// headline and the rows sit on this player's own side, the prompts at its foot and the other player's status at the opposite
// edge with that player's dot. Set complete shows one headline per state and the placement counter with its lamps and flip.

#include "pbd_overlay_canvas.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"

namespace rsx::overlays::pbd_ui
{
	// `set` is inactive when the session has composed none for this emulation; `flip_elapsed_ms` is how long the placement
	// counter of a rated set has been turning.
	void draw_lobby_panel(compiled_resource& compiled, const pbd::game_overlay::snapshot& panel, const pbd::set_notices::snapshot& set,
		const atlas_ref& atlas, u64 flip_elapsed_ms);
} // namespace rsx::overlays::pbd_ui
