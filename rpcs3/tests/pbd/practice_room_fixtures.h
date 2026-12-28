#pragma once

#include "Emu/PBD/core/practice/pbd_practice_walls.h"

namespace room_fixture
{
	using pbd::practice::walls::point;
	using pbd::practice::walls::polygon;

	// Split straight sides in the closed room; leave joints open and bend one side in the other.
	// Dimensions are test inputs, not a model of any stage.
	inline polygon wall(point a, point b)
	{
		const float dx = b.x - a.x, dz = b.z - a.z;
		const float length = std::hypot(dx, dz);
		return polygon{{{{a.x, -300.f, a.z, 1.f}, {a.x, 820.f, a.z, 1.f},
						   {b.x, 820.f, b.z, 1.f}, {b.x, -300.f, b.z, 1.f}}},
			{-dz / length, 0.f, dx / length, 0.f}, true};
	}

	inline polygon tile(float left, float bottom, float right, float top)
	{
		return polygon{{{{left, 0.f, bottom, 1.f}, {right, 0.f, bottom, 1.f},
						   {right, 0.f, top, 1.f}, {left, 0.f, top, 1.f}}},
			{0.f, 1.f, 0.f, 0.f}, true};
	}

	inline const auto octagon_room = []
	{
		constexpr float r = 7800.f, k = 3200.f;
		constexpr std::array<point, 8> corners{{{-k, -r}, {k, -r}, {r, -k}, {r, k}, {k, r}, {-k, r}, {-r, k}, {-r, -k}}};
		std::vector<polygon> room;
		for (std::size_t i = 0; i < corners.size(); ++i)
		{
			const point a = corners[i], b = corners[(i + 1) % corners.size()];
			if (a.x == b.x || a.z == b.z)
			{
				const point joint{a.x + (b.x - a.x) * .25f, a.z + (b.z - a.z) * .25f};
				room.push_back(wall(a, joint));
				room.push_back(wall(joint, b));
			}
			else
				room.push_back(wall(a, b));
		}
		room.push_back(tile(-r, -r, r, r));
		return room;
	}();

	inline const auto gapped_room = []
	{
		constexpr float r = 7050.f, k = 5750.f;
		// The east seam misses by four units. A shallow inward bend on the north side
		// makes its two panels non-collinear without turning either face away from the centre.
		constexpr point bend{2300.f, r - 180.f};
		return std::array{wall({-k, -r}, {k, -r}), wall({r, -k}, {r, -2000.f}),
			wall({r, -1996.f}, {r, k}), wall({k, r}, bend), wall(bend, {-k, r}),
			wall({-r, k}, {-r, -k}), tile(-r, -r, r, r)};
	}();

	inline const auto tiled_floor = []
	{
		std::vector<polygon> grid;
		for (int row = 0; row < 3; ++row)
			for (int col = 0; col < 3; ++col)
			{
				const float x = -5430.f + static_cast<float>(col) * 3620.f;
				const float z = -4830.f + static_cast<float>(row) * 3220.f;
				grid.push_back(tile(x, z, x + 3620.f, z + 3220.f));
			}
		return grid;
	}();
} // namespace room_fixture
