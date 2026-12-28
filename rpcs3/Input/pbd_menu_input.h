#pragma once

#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/practice/pbd_practice_touchpad.h"
#include "Emu/PBD/core/practice/pbd_practice_mouse.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "util/logs.hpp"
#include "util/types.hpp"

#include <atomic>
#include <optional>
#include <unordered_map>

// What RPCS3's own mouse, keyboard and pad handlers ask about the menus of Practice and the in-game Settings menu.
namespace pbd::menu_input
{
	// Whether the pointer belongs to Practice's menus. It still does while a button pressed in a menu is held, also after the
	// menu closed, so its release does not reach the game.
	inline bool practice_owns_pointer() noexcept
	{
		return pbd::practice::requested() && (pbd::practice::input_claim().load(std::memory_order_acquire) ||
												 pbd::practice::mouse::captured_buttons().load(std::memory_order_acquire));
	}

	// Whether it belongs to one of the menus.
	inline bool owns_pointer() noexcept
	{
		return practice_owns_pointer() || pbd::settings_menu::pointer_owned();
	}

	// In Practice a click of the touchpad is SELECT or START. `keys` holds a pad's values by its own key numbers, and `x` is
	// where the finger rests, 0 at the left edge and 1 at the right.
	inline void apply_touchpad_click(pbd::practice::controls::touchpad_click& click, std::unordered_map<u32, u16>& keys, u32 touchpad,
		u32 select, u32 start, std::optional<float> x, const logs::channel& log)
	{
		const bool was_down = click.down;
		const auto button = click.update(keys[touchpad] != 0, x, pbd::practice::controls::touchpad_enabled());
		if (button && !was_down)
			log.notice("Practice: touchpad click is %s", click.describe());
		if (button & pbd::pad_bits::select)
			keys[select] = 255;
		if (button & pbd::pad_bits::start)
			keys[start] = 255;
	}
} // namespace pbd::menu_input
