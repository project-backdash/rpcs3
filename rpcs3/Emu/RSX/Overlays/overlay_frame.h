#pragma once

#include <cstddef>

namespace rsx::overlays
{
	constexpr std::size_t one_percent_count(std::size_t samples)
	{
		return samples / 100 + (samples % 100 != 0);
	}

	// Capture is drawn before the screen pass for the same flip.
	template <typename View, typename Clock>
	void finish_pass(View& view, bool capture, Clock now)
	{
		if (!capture)
			view.update(now());
	}

	template <typename Area>
	Area gl_sdf_viewport(Area viewport, bool flip_vertically)
	{
		// The offscreen vertex pass already reverses OpenGL's usual Y inversion.
		return flip_vertically ? viewport : viewport.flipped_vertical();
	}
}
