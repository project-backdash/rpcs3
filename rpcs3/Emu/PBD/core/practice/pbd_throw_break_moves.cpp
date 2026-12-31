#include "Emu/PBD/core/practice/pbd_throw_break_moves.h"

namespace pbd::throw_break
{
	u32 direction_fields(u16 held, u16 pressed, u32 previous, u16 old_held, u8 facing) noexcept
	{
		const u16 held_way = held & direction_bits, before = static_cast<u16>(previous) & direction_bits;
		const u16 changed_way = (pressed & direction_bits) ? static_cast<u16>((held | pressed) & direction_bits) : held_way == before ? u16{0} :
		                                                                                                                                held_way;
		const u32 digit = numpad(held_way, facing);
		u32 changed = numpad(changed_way, facing);
		if (changed == 5)
			changed = (old_held & 0x20) || digit != 5 ? 0 : 5;
		u32 held_field = 1u << digit, changed_field = 1u << changed;
		const u32 extra = (held & pad_bits::l1 ? 0x2000u : 0u) | (held & pad_bits::r1 ? 0x4000u : 0u) | (pressed & pad_bits::l1 ? 0x800u : 0u) |
		                  (pressed & pad_bits::r1 ? 0x1000u : 0u);
		held_field |= extra;
		changed_field |= extra;
		return held_field << 16 | (changed_field & 0xffff);
	}

	escape_view recording_v2::escapes_at(const actor_view& fighter, const move_span& span, bool tech_rolls, hold_status hold, u32 ahead) noexcept
	{
		escape_view view;
		if (!fighter.human || !span.readable)
			return view;
		const bool held = hold != hold_status::none && fighter.move_moveset != fighter.moveset;
		u32 landing = 0x10000;
		for (u32 at = 0; at < span.count; ++at)
		{
			const escape_window& window = span.windows[at];
			if (window.landing && !tech_rolls)
				landing = std::min<u32>(landing, window.first);
			if (fighter.frame < window.first || fighter.frame > window.last || (!held && !window.breaks) || (window.landing && !tech_rolls))
				continue;
			const u16 buttons = word_buttons(window.buttons);
			view.buttons = static_cast<u16>(view.buttons | buttons);
			if (!window.sequence)
				view.timed = static_cast<u16>(view.timed | buttons);
			view.directions = view.directions || (window.directions && fighter.facing <= 1);
		}
		if (held && hold == hold_status::continuing && fighter.frame + ahead < landing)
		{
			view.buttons = static_cast<u16>(view.buttons | escape_buttons);
			view.continuing = true;
		}
		return view;
	}
} // namespace pbd::throw_break
