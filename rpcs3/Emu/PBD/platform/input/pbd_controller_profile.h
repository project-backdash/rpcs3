#pragma once

#include "Emu/PBD/core/display/pbd_clip_button.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/practice/pbd_practice_touchpad.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace pbd::controllers
{
	// In Practice a taught half-axis contributes only to its own direction. In a match one taught direction covers its
	// whole axis, unless the opposite direction is taught too.
	inline void taught_sticks(state& value, const raw_state& raw, const layout& overrides, bool practice)
	{
		for (unsigned first : {up, left})
		{
			float combined = 0.f;
			bool assigned = false;
			const auto taught = [&](unsigned a)
			{
				const auto& b = overrides[a];
				return b && b->type == binding::axis && b->index < raw.axes.size();
			};
			const bool halves = practice || (taught(first) && taught(first + 1));
			for (unsigned a : {first, first + 1})
			{
				const auto& b = overrides[a];
				if (!taught(a))
					continue;
				const float magnitude = (raw.axes[b->index] - b->rest) * static_cast<float>(b->direction);
				const float sign = a == first ? -1.f : 1.f;
				if (halves)
					combined += sign * std::clamp(magnitude, 0.f, 1.f);
				else
					combined = std::clamp(sign * magnitude, -1.f, 1.f);
				assigned = true;
			}
			if (assigned)
				value.sticks[first == up ? 1 : 0] = combined;
		}
	}

	// A shared default face button is an attack, not an independent Practice stick click.
	inline void practice_stick_click(state& value, const layout& defaults, const layout& taught)
	{
		if (!(value.buttons & bit(r3)) || !defaults[r3] || taught[r3])
			return;
		for (unsigned face : {cross, circle, square, triangle})
			if ((value.buttons & bit(face)) && defaults[face] && !taught[face] && same_input(*defaults[r3], *defaults[face]))
				value.buttons &= ~bit(r3);
	}

	struct pad_preferences
	{
		layout taught{};
		std::string family;
		clips::pad_button clip;
		practice::controls::touchpad_mode touch = practice::controls::touchpad_mode::split;
	};

	class controller_profile
	{
		std::optional<std::int64_t> stamp;

	public:
		pad_preferences saved;
		std::array<std::string, count> prompts{};

		bool shares_click(const layout& defaults, unsigned button) const
		{
			return !saved.taught[button] && !saved.taught[touchpad] && defaults[button] && defaults[touchpad] &&
			       same_input(*defaults[button], *defaults[touchpad]);
		}

		void remove_shared_click(const layout& defaults, state& value) const
		{
			if (value.buttons & bit(touchpad))
				for (const unsigned button : {select, start})
					if (shares_click(defaults, button))
						value.buttons &= ~bit(button);
		}

		bool refresh(std::int64_t revision, const layout& defaults, auto read)
		{
			if (stamp == revision)
				return false;
			saved = read();
			prompts = prompt_bindings(defaults, saved.taught);
			if (defaults[touchpad])
			{
				const auto action = saved.touch == practice::controls::touchpad_mode::start ? start : select;
				for (const unsigned button : {select, start})
					if (shares_click(defaults, button) && saved.touch != practice::controls::touchpad_mode::split && button != action)
						prompts[button] = "key:Unbound";
				if (!defaults[action] && !saved.taught[action])
					prompts[action] = "touchpad";
			}
			stamp = revision;
			return true;
		}
	};
} // namespace pbd::controllers
