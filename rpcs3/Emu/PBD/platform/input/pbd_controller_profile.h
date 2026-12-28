#pragma once

#include "Emu/PBD/core/display/pbd_clip_button.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/practice/pbd_practice_touchpad.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace pbd::controllers
{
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

		bool refresh(std::int64_t revision, const layout& defaults, auto read)
		{
			if (stamp == revision)
				return false;
			saved = read();
			prompts = prompt_bindings(defaults, saved.taught);
			if (defaults[touchpad])
			{
				const auto action = saved.touch == practice::controls::touchpad_mode::start ? start : select;
				if (!defaults[action] && !saved.taught[action])
					prompts[action] = "touchpad";
			}
			stamp = revision;
			return true;
		}
	};
} // namespace pbd::controllers
