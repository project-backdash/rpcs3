#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_random.h"
#include "practice_room_fixtures.h"

namespace
{
	using pbd::test::check;

	void sample_arena(const pbd::practice::walls::boundary& arena)
	{
		namespace geometry = pbd::practice::walls;
		unsigned near_wall = 0, interior = 0;
		std::optional<geometry::pair_placement> previous;
		unsigned changed = 0;
		for (std::uint32_t seed = 0; seed < 4096; ++seed)
		{
			const auto pair = pbd::practice::random_position(arena, seed);
			check(pair.has_value(), "a roomy verified arena produces a position");
			const auto repeated = pbd::practice::random_position(arena, seed);
			check(repeated && repeated->actors[0].x == pair->actors[0].x &&
					  repeated->actors[0].z == pair->actors[0].z && repeated->actors[1].x == pair->actors[1].x &&
					  repeated->actors[1].z == pair->actors[1].z,
				"retries keep the same requested position");
			for (const auto actor : pair->actors)
				check(geometry::contains(arena, actor, 750.f), "each fighter has the conservative wall clearance");
			check(geometry::pair_clear(arena, pair->actors), "no wall or obstacle separates the fighters");
			check(std::abs(geometry::distance(pair->actors[0], pair->actors[1]) - 2000.f) < .01f,
				"the fighters keep the native centre separation");
			const float closest = std::min(geometry::nearest_wall(arena, pair->actors[0]),
				geometry::nearest_wall(arena, pair->actors[1]));
			near_wall += closest < 1100.f;
			interior += closest > 1500.f;
			changed += previous && (previous->actors[0].x != pair->actors[0].x || previous->actors[0].z != pair->actors[0].z);
			previous = pair;
		}
		// Seeds are entropy words, so both wall practice and translated interior starts must be reachable.
		check(near_wall > 500 && interior > 500 && changed > 3500, "the sample includes walls and varied interior spots");
	}
} // namespace

PBD_TEST(PbdPracticeRandom, PositionsFillAClosedRoom)
{
	namespace geometry = pbd::practice::walls;
	const auto octagon = geometry::survey(room_fixture::octagon_room);
	check(octagon.path != geometry::wall_path::none, "the closed convex room is supported");
	sample_arena(octagon.arena);
}

PBD_TEST(PbdPracticeRandom, PositionsFillARoomWithGaps)
{
	namespace geometry = pbd::practice::walls;
	const auto gapped = geometry::survey(room_fixture::gapped_room);
	check(gapped.path != geometry::wall_path::none, "the gapped room is supported");
	sample_arena(gapped.arena);
}

PBD_TEST(PbdPracticeRandom, RoomsWithoutWallsAreRefused)
{
	namespace geometry = pbd::practice::walls;
	const auto tiles = geometry::survey(room_fixture::tiled_floor);
	check(!pbd::practice::random_position(tiles.arena, 1),
		"a floor-only collection needs a separate floor reader");
	geometry::boundary unavailable;
	check(!pbd::practice::random_position(unavailable, 1), "unsupported geometry is refused");
	unavailable.supported = true;
	check(!pbd::practice::random_position(unavailable, 1), "an unbounded floor needs a separate floor reader");
}

PBD_TEST(PbdPracticeRandom, ImpossibleDistancesAreRefused)
{
	namespace geometry = pbd::practice::walls;
	const auto octagon = geometry::survey(room_fixture::octagon_room);
	check(!pbd::practice::random_position(octagon.arena, 1, {0.f, 2000.f}), "zero clearance is refused");
	check(!pbd::practice::random_position(octagon.arena, 1, {750.f, -1.f}), "negative separation is refused");
	check(!pbd::practice::random_position(octagon.arena, 1, {750.f, 100000.f}),
		"a pair that cannot fit in the arena is refused");
	check(!pbd::practice::random_position(octagon.arena, 1,
			  {std::numeric_limits<float>::quiet_NaN(), 2000.f}),
		"nonfinite options are refused");
}
