#pragma once

#include <string>

// The control bar along the foot of every screen drawn over the game, on the overlays' 1280 x 720 canvas.
namespace pbd::control_bar
{
	// Where the shade under it starts, the line its prompts stand on and the edges they keep inside.
	inline constexpr float top = 628.f, centre = 693.f, left = 56.f, right = 1224.f;

	// One group: the buttons as glyph tokens ("{cross}", "{l1}/{r1}", "{dpad:ud}") and what they do.
	struct prompt
	{
		std::string keys, label;
		bool operator==(const prompt&) const = default;
	};
} // namespace pbd::control_bar
