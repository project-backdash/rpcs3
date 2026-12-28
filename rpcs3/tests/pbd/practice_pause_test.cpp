#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_game_pause.h"

#include <cstdint>

using pbd::test::check;

PBD_TEST(PbdPracticePause, APausePressTheGameIgnoredIsRepeated)
{
	using namespace pbd::practice::controls;
	// pause_press_lost(injected, injected_at, boundary, readable, paused)
	check(!pause_press_lost(true, 100, 101, true, false) && !pause_press_lost(true, 100, 103, true, false),
		"the game shows the pause one boundary after the press; the press is not repeated before pause_retry_frames");
	check(pause_press_lost(true, 100, 104, true, false), "a press the game has not answered in pause_retry_frames is armed again");
	check(!pause_press_lost(true, 100, 140, true, true) && !pause_press_lost(true, ~0u, 140, true, false),
		"a shown pause, and a press the game already answered, are never repeated");
	check(!pause_press_lost(false, 100, 140, true, false) && !pause_press_lost(true, 100, 140, false, false),
		"nothing injected, or an unreadable pause state, arms nothing");
	check(pause_press_lost(true, 100, 90, true, false), "a rewind that took the press's frame away arms it again");
}

PBD_TEST(PbdPracticePause, AResumeTheGameIgnoredIsPressedAgain)
{
	using namespace pbd::practice::controls;
	using outcome = resume_watch::outcome;
	{
		resume_watch watch;
		check(watch.update(5, true, true, true) == outcome::none && !watch.in_flight(), "nothing sent, nothing watched");
		watch.sent(100);
		check(watch.update(101, true, true, true) == outcome::waiting && watch.in_flight(), "the game still paused just after the press");
		check(watch.update(102, true, false, true) == outcome::confirmed && !watch.in_flight() && watch.presses == 0,
			"the game running answers the press");
	}
	{
		resume_watch watch;
		watch.sent(100);
		check(watch.update(100 + resume_retry_frames - 1, true, true, true) == outcome::waiting, "not lost before resume_retry_frames");
		check(watch.update(100 + resume_retry_frames, true, true, true) == outcome::resend && !watch.in_flight() && watch.presses == 1,
			"a press the game ignored is sent again while the resume is still wanted");
		for (std::uint32_t press = 2; press <= resume_presses; ++press)
		{
			watch.sent(200 * press);
			const auto result = watch.update(200 * press + resume_retry_frames, true, true, true);
			check(press < resume_presses ? result == outcome::resend : result == outcome::given_up, "resume_presses at most");
		}
		check(!watch.in_flight() && watch.presses == 0, "a given-up resume leaves nothing behind");
	}
	{
		resume_watch watch;
		watch.sent(100);
		check(watch.update(100 + resume_retry_frames, true, true, false) == outcome::given_up,
			"a new START or the menu reopening gives the resume up instead of repeating it");
		watch.sent(100);
		check(watch.update(100 + resume_retry_frames, false, true, true) == outcome::given_up, "an unreadable pause repeats nothing");
		watch.sent(100);
		check(watch.update(90, true, true, true) == outcome::given_up, "a rewind that took the press away gives it up");
	}
}

PBD_TEST(PbdPracticePause, AFrameThatRanIsNoPause)
{
	using namespace pbd::practice::controls;
	// The game's pause as read: a set flag on a boundary whose frame ran is stale.
	check(frame_ran(true, 10, true, 11) && !frame_ran(true, 10, true, 10), "the counter moving means the frame ran");
	check(!frame_ran(false, 10, true, 11) && !frame_ran(true, 10, false, 11), "an unreadable counter proves nothing");
	check(native_paused(true, false) && !native_paused(true, true) && !native_paused(false, false),
		"the flag counts only while the game stands still");
}

PBD_TEST(PbdPracticePause, APauseWithNothingOfPracticesAroundItIsUnowned)
{
	using namespace pbd::practice::controls;
	// Who owns the game's pause: pause_scene{fight, flag, paused, game_menu, menu, requested, resuming}.
	const pause_scene stray{true, true, true, true, false, false, false};
	check(pause_unowned(stray), "the game's pause menu with nothing of Practice's around it is unowned");
	check(!pause_unowned({true, true, true, true, true, false, false}) && !pause_unowned({true, true, true, true, false, true, false}) &&
			  !pause_unowned({true, true, true, true, false, false, true}),
		"the menu, a pause asked for and a resume in flight own it");
	check(!pause_unowned({false, true, true, true, false, false, false}), "outside the fight, or on the game's screens, it is the game's");
	check(!pause_unowned({true, true, false, true, false, false, false}), "a stale flag over a running game is no pause");
	check(!pause_unowned({true, true, true, false, false, false, false}), "a hold of the game's without its pause menu is not taken over");
	check(claims_paint(stray, false) && claims_input(stray), "an unowned pause is neither painted nor driven while it waits");
	check(claims_paint({true, true, false, false, false, false, false}, false), "the flag alone already withholds the game's paint");
	check(!claims_input({true, true, false, false, false, false, false}), "but not the controller of a running game");
	check(!claims_paint({}, false) && !claims_input({}), "ordinary fighting claims nothing");
	check(claims_input({false, false, false, false, false, false, true}) && claims_paint({false, false, false, false, false, false, true}, false),
		"a resume in flight keeps both");
}

PBD_TEST(PbdPracticePause, AnUnownedPauseIsTakenOverOnItsSecondBoundary)
{
	using namespace pbd::practice::controls;
	pause_takeover takeover;
	check(!takeover.update(true) && takeover.update(true), "taken over on its second boundary in a row");
	check(!takeover.update(true) && !takeover.update(false) && !takeover.update(true), "a break in the run starts it again");
}

PBD_TEST(PbdPracticePause, AControllersStartNeverReachesTheFight)
{
	using namespace pbd::practice::controls;
	check(fight_word(0x0800 | 0x0040 | 0x1000, true) == (0x0040 | 0x1000), "the fight never passes a controller's START");
	check(fight_word(0x0800, false) == 0x0800, "the game's screens keep it");
}
