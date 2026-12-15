#include "Emu/PBD/core/session/pbd_stage_sync.h"

#include "pbd_test.h"

#include <cstdint>

using namespace pbd::stage_sync;

namespace
{
	// Fixed known answers for a synthetic three-game sequence, including a first game with no stage controllers.
	constexpr std::uint32_t session_seed = 0x01234567;
	constexpr std::uint32_t game2_mob_seed = 0xa392f222u; // game 2, mob batch 1
	constexpr std::uint32_t game3_mob_seed = 0x6eefa4d7u; // game 3, mob batch 1
} // namespace

PBD_TEST(PbdStageSync, ScreenAndMobSeedsFollowTheSessionSeedAndTheMatchNumber)
{
	pbd::test::check(screen_seed(session_seed, 0) == 0x84c88f0cu, "Match 1 screen seed differs from the expected sequence");
	pbd::test::check(screen_seed(session_seed, 1) == 0x0af4d1b1u, "Match 2 screen seed differs from the expected sequence");
	pbd::test::check(screen_seed(session_seed, 2) == 0x90e01a26u, "Match 3 screen seed differs from the expected sequence");
	pbd::test::check(mob_batch_seed(session_seed, 1, 1) == game2_mob_seed, "Game 2 batch seed differs");
	pbd::test::check(mob_batch_seed(session_seed, 2, 1) == game3_mob_seed, "Game 3 batch seed differs");
	pbd::test::check(mob_batch_seed(session_seed, 1, 2) != game2_mob_seed, "Batch 2 reused batch 1's seed");
}

// The style picker uses the low five random bits. Games in a set enter menu segments twelve apart;
// if those segments always have the same two low seed bits, only eight of the 32 tables are reachable.
PBD_TEST(PbdStageSync, MenuSeedsChangeTheGeneratorLowBitsFromGameToGame)
{
	const std::uint32_t first = menu_seed(session_seed, 4) & 3;
	bool changed = false;
	for (std::uint32_t game = 1; game < 8; ++game)
		changed = changed || (menu_seed(session_seed, 4 + 12 * game) & 3) != first;
	pbd::test::check(changed, "Every game of the set reseeded the generator with the same low two bits");
	pbd::test::check(menu_seed(session_seed, 4) == 0xfb999463u, "Game 1's menu seed differs from the derivation");
	pbd::test::check(menu_seed(session_seed, 16) == 0xa59abce1u, "Game 2's menu seed differs from the derivation");
}

PBD_TEST(PbdStageSync, ControllersCreatedInOneTickShareOneBatch)
{
	mob_batches live;
	pbd::test::check(live.open(11) == 1, "The first controller did not open batch 1");
	pbd::test::check(live.open(11) == 0, "A second controller in the same tick opened another batch");
	pbd::test::check(live.open(12) == 2, "A controller in a later tick did not open batch 2");
	pbd::test::check(live.count() == 2, "Two batches were not counted");
}

PBD_TEST(PbdStageSync, EveryMatchStartRestartsTheBatchNumbers)
{
	mob_batches live;
	live.begin_match();
	pbd::test::check(live.open(11) == 1, "Game 2's stage load did not open batch 1");
	pbd::test::check(live.count() == 1, "The recorder did not see the load's batch before game 2's initializer");
	live.begin_match();
	pbd::test::check(live.count() == 0, "Game 2's start kept the batch count");
	pbd::test::check(live.open(29) == 1, "Game 3's stage load did not open batch 1");
}

// The recorder saves the count it sees at the match initializer, after the stage load. A replay boots fresh and runs
// that load again, so it reaches the initializer with the recorded count only when it starts from none.
PBD_TEST(PbdStageSync, AReplayNumbersItsStageLoadsMobBatchesAsTheRecordingDid)
{
	auto replay = epoch::replay(1);
	pbd::test::check(replay.match_seeds == 1, "The replay did not continue the recording's match numbers");
	const std::uint32_t batch = replay.mobs.open(5);
	pbd::test::check(batch == 1, "The replay numbered its fresh controller batch differently from the original");
	pbd::test::check(mob_batch_seed(session_seed, replay.match_seeds, batch) == game2_mob_seed,
		"The replay reseeded its fresh controller batch differently from the original");
	pbd::test::check(replay.reached(1), "The replay did not reach the recorded mob batch count");
	pbd::test::check(!replay.reached(2), "A count other than the recorded one was accepted");
}
