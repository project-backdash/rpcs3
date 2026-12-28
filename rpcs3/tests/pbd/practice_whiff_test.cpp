#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_whiff.h"

#include <cstdint>

using pbd::test::check;

namespace
{
	// Every frame boundary from `from` to `to`.
	void advance(pbd::practice::frames::whiff_tracker& sample, std::uint32_t from, std::uint32_t to)
	{
		for (std::uint32_t frame = from; frame <= to; ++frame)
			sample.boundary(frame);
	}
} // namespace

PBD_TEST(PbdPracticeWhiff, OnlyAnOrderedAttackWindowGivesTheStartup)
{
	using namespace pbd::practice::frames;
	check(startup(10, 11, 30, true) == 10u && !startup(0, 0, 30, true) && !startup(11, 10, 30, true) && !startup(10, 31, 30, true) &&
			  !startup(10, 11, 65535, true),
		"only an ordered attack window inside the move supplies startup");
	check(!startup(10, 11, 30, false), "a nonattack animation cannot supply startup from unrelated window fields");
}

PBD_TEST(PbdPracticeWhiff, AWhiffCountsFromTheLastActiveFrameToTheFirstFreeOne)
{
	using namespace pbd::practice::frames;
	whiff_tracker sample;
	sample.boundary(100);
	sample.commit(0, 10, 10, true, 10);
	advance(sample, 101, 125);
	sample.actionable(0, 10, 26);
	check(sample.latest[0].on_whiff == -17 && sample.latest[0].last_active == 109u && sample.latest[0].ready == 126u,
		"whiff counts from the last active frame to the first stock action frame");
	sample.boundary(126);
	sample.actionable(0, 10, 27);
	check(sample.latest[0].on_whiff == -17, "later idle animation callbacks cannot lengthen the first free frame");
	sample.boundary(127);
	sample.commit(0, 11, 13, true, 14);
	check(!sample.latest[0].on_whiff, "the next attack clears the preceding whiff result");
	advance(sample, 128, 160);
	sample.actionable(0, 11, 34);
	check(sample.latest[0].on_whiff == -21, "a two-frame active window starts recovery after its final active frame");
}

PBD_TEST(PbdPracticeWhiff, AFighterFreeOnTheLastActiveFrameActsAFrameLater)
{
	using namespace pbd::practice::frames;
	whiff_tracker sample;
	sample.boundary(900);
	sample.commit(0, 110, 10, true, 10);
	advance(sample, 901, 909);
	sample.actionable(0, 110, 10);
	check(sample.latest[0].on_whiff == -1, "a window opening on the final active frame has its first action on the next frame");
}

PBD_TEST(PbdPracticeWhiff, AContactOrACancelIsNoWhiff)
{
	using namespace pbd::practice::frames;
	whiff_tracker sample;
	sample.boundary(200);
	sample.commit(0, 20, 10, true, 10);
	advance(sample, 201, 210);
	sample.applied_contact(0);
	sample.boundary(211);
	sample.commit(1, 30, {});
	advance(sample, 212, 225);
	sample.actionable(0, 20, 26);
	check(!sample.latest[0].on_whiff, "a hit is not a whiff");
	sample.reset();
	sample.boundary(300);
	sample.commit(0, 40, 10, true, 10);
	advance(sample, 301, 325);
	sample.actionable(0, 40, 26);
	sample.applied_contact(0);
	check(!sample.latest[0].on_whiff, "a late contact in the same update removes a provisional whiff");
	sample.reset();
	sample.boundary(400);
	sample.commit(0, 60, 10, true, 10);
	advance(sample, 401, 410);
	sample.commit(0, 61, {});
	advance(sample, 411, 425);
	sample.actionable(0, 60, 26);
	check(!sample.latest[0].on_whiff, "an interrupted or cancelled move cannot borrow its former recovery window");
}

PBD_TEST(PbdPracticeWhiff, AWhiffNeedsEveryFrameOfAKnownAttackWindow)
{
	using namespace pbd::practice::frames;
	whiff_tracker sample;
	sample.boundary(500);
	sample.commit(0, 70, 10, true, 10);
	advance(sample, 501, 525);
	sample.actionable(0, 70, 24);
	check(!sample.latest[0].on_whiff, "nonlinear or delayed animation timing stays unavailable");
	sample.reset();
	sample.boundary(600);
	sample.commit(0, 80, 10, true, 10);
	sample.boundary(625);
	sample.actionable(0, 80, 26);
	check(!sample.latest[0].on_whiff, "a clock gap discards whiff timing");
	sample.reset();
	sample.boundary(700);
	sample.commit(0, 90, 10, true);
	advance(sample, 701, 725);
	sample.actionable(0, 90, 26);
	check(!sample.latest[0].on_whiff, "an unqualified attack window does not establish whiff recovery");
	sample.reset();
	sample.boundary(800);
	sample.commit(0, 100, 10, true, 10);
	advance(sample, 801, 825);
	sample.actionable(0, 100, 26);
	sample.reject_recovery(0, 100);
	check(!sample.latest[0].on_whiff && !sample.latest[0].ready, "an unsupported terminal removes any provisional whiff result");
}
