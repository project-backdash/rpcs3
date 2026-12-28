#pragma once

#include "Emu/PBD/core/practice/pbd_practice_wall_geometry.h"

namespace pbd::practice
{
	// A flat floor mesh can bound sampling without physical walls. Only a complete convex union around the origin is accepted.
	std::optional<pbd::practice::walls::boundary> floor_boundary(
		std::span<const pbd::practice::walls::polygon> polygons);
} // namespace pbd::practice
