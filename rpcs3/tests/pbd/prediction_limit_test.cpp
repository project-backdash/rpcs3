#include "pbd_test.h"

#include "Emu/PBD/core/peer/pbd_prediction_limit.h"

#include <cstdint>

using pbd::test::check;

namespace
{
	using namespace pbd::prediction_limit;
	constexpr std::uint32_t delay = 2, lan = 1, bound = 8;
	constexpr std::uint32_t nearer_here = 4; // near_limit(delay, lan, bound)

	std::uint32_t run(state& s, std::uint32_t boundaries, double lead, bool waited, bool valid = true, std::uint32_t link = lan)
	{
		std::uint32_t limit = bound;
		for (std::uint32_t i = 0; i < boundaries; ++i)
			limit = step(s, valid, lead, waited, delay, link, bound);
		return limit;
	}
} // namespace

PBD_TEST(PbdPredictionLimit, APeerLevelWithTheOtherPredictsToTheSessionBound)
{
	state s;
	check(run(s, 600, 0.4, false) == bound);
	check(!s.nearer);
}

PBD_TEST(PbdPredictionLimit, TwoSlowPCsOrAPeerThatIsBehindNeverBringTheLimitNearer)
{
	// Both PCs slow: neither leads. The slower of two: its lead is negative. Both wait at times; neither qualifies.
	state level, behind;
	check(run(level, 600, 0.2, true) == bound);
	check(run(behind, 600, -6.5, true) == bound);
	check(!level.nearer && !behind.nearer);
}

PBD_TEST(PbdPredictionLimit, LatePacketsAndJitterSpikesDoNotBringTheLimitNearer)
{
	state s;
	// A burst pushes the lead up for less than a second, again and again; it never lasts.
	for (int burst = 0; burst < 20; ++burst)
	{
		check(run(s, enter_after - 1, 6.0, true) == bound);
		check(run(s, 5, 0.3, false) == bound);
	}
	// A lead that wobbles around the threshold counts only while it is above it without a break.
	for (int i = 0; i < 600; ++i)
		check(step(s, true, i % 40 == 0 ? 1.9 : 2.6, true, delay, lan, bound) == bound);
	check(!s.nearer);
}

PBD_TEST(PbdPredictionLimit, ALeadThatLastsASecondBringsTheLimitNearAndKeepsItWhileThePeerWaits)
{
	state s;
	check(run(s, enter_after - 1, 7.5, true) == bound);
	check(run(s, 1, 7.5, true) == nearer_here);
	// The other PC stays slow: this peer waits at the nearer limit on most frames, a couple of frames ahead.
	for (int i = 0; i < 3000; ++i)
		check(step(s, true, 2.2, i % 7 != 0, delay, lan, bound) == nearer_here);
	check(s.nearer);
}

PBD_TEST(PbdPredictionLimit, TwoSecondsWithoutWaitingReturnTheSessionBound)
{
	state s;
	run(s, enter_after, 7.5, true);
	check(run(s, leave_after - 1, 0.5, false) == nearer_here);
	check(run(s, 1, 0.5, false) == bound);
	check(!s.nearer && s.leading == 0);
	// One wait while still ahead starts the two seconds again.
	run(s, enter_after, 7.5, true);
	run(s, leave_after - 1, 2.5, false);
	check(run(s, 1, 2.5, true) == nearer_here);
	check(run(s, leave_after - 1, 2.5, false) == nearer_here);
	check(run(s, 1, 2.5, false) == bound);
}

PBD_TEST(PbdPredictionLimit, WaitsAtALevelLeadAreTheLinkAndReturnTheSessionBound)
{
	// After a pause the lead spikes for a while and the limit comes nearer. The other PC then keeps the pace, but the
	// link is deep enough that this peer still waits at the nearer limit: with no lead left, those waits do not keep it.
	state s;
	run(s, enter_after, 30.0, true);
	check(s.nearer);
	check(run(s, leave_after - 1, 0.2, true) == nearer_here);
	check(run(s, 1, 0.2, true) == bound);
	check(!s.nearer);
}

PBD_TEST(PbdPredictionLimit, ALeadThatChangesSidesLeavesTheNearerLimit)
{
	state s;
	run(s, enter_after, 6.0, true);
	check(s.nearer);
	// The other PC recovers and this one falls behind: it waits no longer at its own limit.
	check(run(s, leave_after, -3.0, false) == bound);
	check(!s.nearer);
	// Behind, it never comes nearer again, however long.
	check(run(s, 600, -3.0, true) == bound);
}

PBD_TEST(PbdPredictionLimit, ALeadThatIsNotMeasuredNeverCounts)
{
	state s;
	check(run(s, 600, 9.0, true, false) == bound);
	check(!s.nearer);
	// Nor does it keep the nearer limit once lead estimates stop arriving.
	run(s, enter_after, 9.0, true);
	check(s.nearer);
	check(run(s, leave_after, 9.0, true, false) == bound);
}

PBD_TEST(PbdPredictionLimit, TheNearLimitCoversTheDelayAndTheLinkAndStaysInsideTheBound)
{
	check(near_limit(1, 0, 8) == 3);
	check(near_limit(2, 1, 8) == 4);
	check(near_limit(1, 3, 8) == 5);
	check(near_limit(5, 1, 8) == 7);
	check(near_limit(1, 6, 8) == 8);
	check(near_limit(1, 20, 8) == 8);
	check(near_limit(1, 0, 2) == 2);
	for (std::uint32_t d = 1; d <= 7; ++d)
		for (std::uint32_t link = 0; link <= 12; ++link)
			check(near_limit(d, link, 8) >= d && near_limit(d, link, 8) <= 8 && near_limit(d, link, 8) >= std::min<std::uint32_t>(8, link + 2));
	// On a link that needs the whole bound the rule changes nothing even when it engages.
	state s;
	check(run(s, 600, 7.0, true, true, 6) == bound);
}
