#pragma once

#include "util/types.hpp"

class ppu_thread;

namespace pbd::practice::paint
{
	// The pause object's draw and the point it leaves through, the menu text formatter it runs, and the menu resource
	// draw that pause_resource_draw names.
	inline constexpr u32 pause_draw = 0x1eed14, pause_draw_exit = 0x1eedd0, menu_text_draw = 0x139d44, menu_resource_draw = 0x108248;
	void claim_paint(bool owned, u64 generation) noexcept;
	bool suppress_paint(ppu_thread& ppu, u32 address) noexcept;
	bool screen_returned() noexcept;
} // namespace pbd::practice::paint
