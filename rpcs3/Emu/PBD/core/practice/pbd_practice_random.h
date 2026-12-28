#pragma once

#include "Emu/PBD/core/practice/pbd_practice_wall_geometry.h"

namespace pbd::practice
{
	struct random_position_options
	{
		float clearance = 750.f;
		float separation = 2000.f;
	};

	// Entropy is supplied by the caller. Sampling never consumes the game's random sequence, and one request keeps one seed.
	std::optional<walls::pair_placement> random_position(
		const walls::boundary& arena, std::uint32_t seed, const random_position_options& options = {});
} // namespace pbd::practice
