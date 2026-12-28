#include "Emu/PBD/core/practice/pbd_practice_chords.h"

namespace pbd::practice::controls
{
	std::uint16_t select_modifier::filter(std::uint16_t word, bool select_down, std::uint16_t still_held) noexcept
	{
		if (select_down)
		{
			withheld = static_cast<std::uint16_t>((word | still_held) & buttons);
			return 0;
		}
		withheld = static_cast<std::uint16_t>(withheld & (word | still_held));
		return static_cast<std::uint16_t>(word & ~withheld);
	}

	std::uint16_t chord_window::update(std::uint16_t pad, std::uint16_t pressed, std::uint32_t boundary) noexcept
	{
		// A Cross pressed under SELECT is already a chord, and a Cross paired once is spent: a SELECT released and pressed
		// again (or a touchpad click that bounces) must not pair the same Cross a second time and restart twice.
		if (!(pad & pad_bits::cross))
			cross_down_at = ~0u;
		else if (pressed & pad_bits::cross)
			cross_down_at = (pad & pad_bits::select) ? ~0u : boundary;
		if ((pressed & pad_bits::select) && (pad & pad_bits::cross) && !(pressed & pad_bits::cross) && cross_down_at != ~0u &&
			boundary >= cross_down_at && boundary - cross_down_at <= late_select_frames)
		{
			cross_down_at = ~0u;
			return static_cast<std::uint16_t>(pressed | pad_bits::cross);
		}
		return pressed;
	}

	bool record_stop::update(std::uint16_t pad, std::uint16_t pressed, std::uint32_t boundary, std::size_t recorded, std::size_t& tail) noexcept
	{
		tail = 0;
		if (!(pad & pad_bits::circle))
			circle_down_at = ~0u;
		else if (pressed & pad_bits::circle)
		{
			circle_down_at = (pad & pad_bits::select) ? ~0u : boundary;
			circle_from = recorded;
		}
		// Both down, and one of them new at this boundary: a chord held from before is not pressed again.
		if (!(pad & pad_bits::select) || !(pad & pad_bits::circle) || !(pressed & (pad_bits::select | pad_bits::circle)))
			return false;
		if ((pressed & pad_bits::select) && !(pressed & pad_bits::circle) && circle_down_at != ~0u && boundary >= circle_down_at &&
			boundary - circle_down_at <= late_select_frames && recorded >= circle_from)
			tail = recorded - circle_from;
		return true;
	}

	bool menu_start::update(bool start_down, bool start_pressed, bool select_down, bool restart_select, bool idle, bool ready) noexcept
	{
		if (!start_down || !idle || (select_down && !restart_select))
		{
			armed = false;
			return false;
		}
		if (start_pressed)
			armed = true;
		if (!armed || !ready)
			return false;
		armed = false;
		return true;
	}
} // namespace pbd::practice::controls
