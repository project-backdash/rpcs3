#pragma once

#include "Emu/PBD/core/practice/pbd_practice_wall_classification.h"

namespace pbd::practice::walls
{
	// Nearest finite wall segment facing a unit ray from the stage origin. A plane extended beyond its polygon can produce
	// a destination through a corner, so the hit must lie on the segment itself, including its finite extent.
	std::optional<crossing> cast(std::span<const segment> walls, point direction);

	// Where a ray from the stage origin meets the arena. The general reading also tries up to 30 degrees either side.
	std::optional<crossing> intersect(const boundary& arena, point direction);

	float distance_to(const segment& wall, point p);

	// Plan-view distance from p to the nearest wall or obstacle segment.
	float nearest_wall(const boundary& arena, point p);

	// Whether a point is inside the arena: inside every wall plane for the strict reading, or clear and reachable from
	// the stage origin for the general one.
	bool contains(const boundary& arena, point p, float clearance);

	// A point is walled in when the ray from the origin through it meets a restart wall; rays a quarter degree either
	// side count too.
	bool enclosed(const boundary& arena, point p);

	// A pair is a restart only when each fighter is walled in and nothing stands between them.
	bool pair_clear(const boundary& arena, const std::array<point, 2>& actors);

	// Direction from the stage origin to the wall a position uses. Placement and its clearance check must share it.
	point wall_ray(position target);

	// Match each fighter's reach toward the wall to the spot it will occupy. A back-wall start already
	// gives the farther spot the full separation along the inward normal. Side starts separate the pair along the tangent.
	float anchor_clearance(position target, bool switched, float separation, std::array<float, 2> reach);

	// Places the restart pair at the wall. Both centres must pass contains(), and the general reading also pair_clear().
	std::optional<pair_placement> place(const boundary& arena, position target, float clearance, float separation,
		std::optional<std::array<float, 2>> spot_clearance = {});
} // namespace pbd::practice::walls
