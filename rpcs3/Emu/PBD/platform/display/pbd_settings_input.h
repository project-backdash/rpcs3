#pragma once

#include "Emu/PBD/core/display/pbd_settings_controller.h"

namespace pbd::settings_menu
{
	// A moved row can put a leave action under the pointer or one pad step away.
	inline bool rows_settled(std::uint64_t changed, std::uint64_t composed, std::uint64_t now)
	{
		return !changed || (composed > changed && now >= changed && now - changed >= 250);
	}

	inline effect poll_rows(controller& menu, model& view, word held, std::uint64_t now, bool settled)
	{
		if (!settled && menu.level == page::top && !menu.dropdown)
		{
			menu.repeat = 0;
			menu.release_required = true;
		}
		return menu.poll(view, held, now);
	}
}
