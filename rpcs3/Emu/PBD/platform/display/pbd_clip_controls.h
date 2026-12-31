#pragma once

#include "Emu/PBD/core/display/pbd_settings_controller.h"

namespace pbd::clips
{
	// A Cross already sampled on Stop must not start the next recording when the worker reports idle.
	inline bool refresh_row(settings_menu::controller& menu, settings_menu::model& model, bool available, bool recording)
	{
		const bool on_record = menu.open && menu.level == settings_menu::page::top &&
			menu.focused_entry(model) == settings_menu::entry::record;
		if (!settings_menu::set_clips(model, available, recording))
			return false;
		if (on_record)
			menu.previous |= settings_menu::cross;
		return true;
	}

	template <class Take, class Release>
	bool sync_save_key(bool background, bool registered, Take take, Release release)
	{
		if (background)
			return registered || take();
		if (registered)
			release();
		return false;
	}
} // namespace pbd::clips
