#pragma once

#include "Emu/PBD/core/input/pbd_controller_display.h"

namespace pbd::controllers
{
	// When a frame picked its atlas with a specific controller, borrow that same mapping for every glyph.
	template <class Draw>
	auto with_display(const display* shown, Draw draw)
	{
		if (shown)
			return draw(*shown);
		return draw(read_display());
	}
}
