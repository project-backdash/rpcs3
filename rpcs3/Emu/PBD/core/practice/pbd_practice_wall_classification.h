#pragma once

#include "Emu/PBD/core/practice/pbd_practice_wall_geometry.h"

namespace pbd::practice::walls
{
	// Finite, bounded, homogeneous vertices, a finite unit normal with no w component, and every vertex on that plane.
	bool well_formed(const polygon& polygon);

	// Floors share the wall record type, so only one closed, inward, convex boundary counts; anything ambiguous goes to
	// the general reading.
	boundary classify(std::span<const polygon> polygons);

	// Where a non-horizontal polygon crosses floor level, as the farthest pair of crossing points; nothing when it does
	// not.
	std::optional<std::array<point, 2>> floor_section(const polygon& polygon);

	// Use the strict closed-convex reading when it fits, otherwise the general reading. Counts come from the general
	// pass so diagnostics describe the same polygons with either reading.
	wall_survey survey(std::span<const polygon> polygons);
} // namespace pbd::practice::walls
