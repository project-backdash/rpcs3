#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_floor.h"
#include "Emu/PBD/core/practice/pbd_practice_random.h"
#include "practice_room_fixtures.h"

namespace
{
	using pbd::test::check;
} // namespace

PBD_TEST(PbdPracticeFloor, RandomPositionsStayOnAFlatFloor)
{
	namespace geometry = pbd::practice::walls;
	const auto arena = pbd::practice::floor_boundary(room_fixture::tiled_floor);
	check(arena.has_value(), "a flat floor union admits a convex outline");
	for (std::uint32_t seed = 0; seed < 4096; ++seed)
	{
		const auto pair = pbd::practice::random_position(*arena, seed);
		check(pair.has_value(), "the floor has a valid random pair");
		for (const auto at : pair->actors)
		{
			check(geometry::contains(*arena, at, 750.f), "pair remains inside the floor clearance");
			// The tiles span x -5430..5430 and z -4830..4830, and the clearance is 750.
			check(at.x >= -4680.f && at.x <= 4680.f && at.z >= -4080.f && at.z <= 4080.f,
				"pair stays inside the extent of the tiles less the clearance");
		}
		check(std::abs(geometry::distance(pair->actors[0], pair->actors[1]) - 2000.f) < .01f,
			"pair preserves restart separation");
	}
}

PBD_TEST(PbdPracticeFloor, OnlyAWholeFlatGridIsAFloor)
{
	check(!pbd::practice::floor_boundary(room_fixture::octagon_room), "physical-wall collection uses its own reading");
	check(!pbd::practice::floor_boundary({}), "empty floor is refused");
	auto incomplete = std::vector(room_fixture::tiled_floor.begin(), room_fixture::tiled_floor.end());
	incomplete.erase(incomplete.begin() + 4); // Middle cell of the 3-by-3 grid.
	check(!pbd::practice::floor_boundary(incomplete), "missing internal cell is refused");
	auto duplicate = std::vector(room_fixture::tiled_floor.begin(), room_fixture::tiled_floor.end());
	duplicate.push_back(duplicate.front());
	check(!pbd::practice::floor_boundary(duplicate), "duplicate cell is refused");
	auto malformed = std::vector(room_fixture::tiled_floor.begin(), room_fixture::tiled_floor.end());
	malformed[0].vertices[0][1] = 10.f;
	check(!pbd::practice::floor_boundary(malformed), "different floor elevation is refused");
}
