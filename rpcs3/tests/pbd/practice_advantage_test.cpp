#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_model.h"

#include <cstdint>
#include <optional>

using pbd::test::check;

namespace
{
	std::optional<pbd::practice::frames::readiness_reading> free_on(std::uint32_t cursor)
	{
		pbd::practice::frames::readiness_reading out;
		out.free = cursor;
		return out;
	}
} // namespace

PBD_TEST(PbdPracticeAdvantage, AContactGivesTheDefendersFreeFrameMinusTheAttackers)
{
	using namespace pbd::practice::frames;
	calculator sample;
	// One-based cursors: an attack starting at 31 is free on frame 47. A reaction starting at 37 is free on 50.
	sample.commit_reading(1, 900, 11, 1, free_on(1), false);
	sample.commit_reading(0, 100, 31, 1, free_on(17), true);
	check(sample.latest[0].move == 100u && !sample.latest[0].contacted && !sample.latest[0].advantage, "an attack starts with no result");
	sample.applied_contact(0, contact::block, 36);
	check(sample.latest[0].contacted && sample.latest[0].outcome == contact::block && !sample.latest[0].advantage,
		"the contact is known before the reaction starts");
	sample.commit_reading(1, 200, 37, 1, free_on(14), false);
	check(sample.latest[0].advantage == 3 && sample.latest[0].attacker_ready == 47 && sample.latest[0].defender_ready == 50 &&
			  sample.latest[0].reaction == 200u,
		"the reaction's first frame publishes block advantage: defender ready minus attacker ready");
	sample.commit_reading(1, 900, 52, 1, free_on(1), false);
	sample.commit_reading(0, 901, 54, 1, free_on(1), false);
	check(sample.latest[0].advantage == 3 && sample.latest[0].move == 100u, "the value stays until that side's next attack");
	sample.commit_reading(0, 100, 100, 1, free_on(17), true);
	check(!sample.latest[0].contacted && !sample.latest[0].advantage, "the next attack clears the previous result");
	sample.applied_contact(0, contact::hit, 105);
	sample.commit_reading(1, 201, 106, 1, free_on(20), false);
	check(sample.latest[0].advantage == 9 && sample.latest[0].outcome == contact::hit, "a hit reaction gives hit advantage");
	// A low on frame 13 of a move that recovers crouching at cursor 54, blocked crouching (reaction ends crouching at 19).
	sample.commit_reading(0, 101, 200, 1, free_on(54), true);
	sample.applied_contact(0, contact::block, 212);
	sample.commit_reading(1, 202, 213, 1, free_on(19), false);
	check(sample.latest[0].advantage == -22, "a crouching reaction against a crouching recovery is a number");
	sample.commit_reading(0, 107, 700, 1, free_on(26), true);
	sample.applied_contact(0, contact::block, 709);
	sample.commit_reading(1, 209, 710, 3, free_on(21), false);
	check(sample.latest[0].advantage == 3, "a reaction entered at a later cursor counts from that cursor");
}

PBD_TEST(PbdPracticeAdvantage, TheLastHitGivesTheAdvantage)
{
	using namespace pbd::practice::frames;
	calculator sample;
	// A two-move string: each hit gives its own value and the last one stays.
	sample.commit_reading(0, 104, 500, 1, free_on(30), true);
	sample.applied_contact(0, contact::block, 512);
	sample.commit_reading(1, 205, 513, 1, free_on(19), false);
	check(sample.latest[0].advantage == 2, "the string's first hit has its value");
	sample.commit_reading(0, 105, 520, 1, free_on(40), true);
	check(sample.latest[0].move == 105u && !sample.latest[0].advantage, "the follow-up starts a new result");
	sample.applied_contact(0, contact::block, 534);
	sample.commit_reading(1, 206, 535, 1, free_on(25), false);
	check(sample.latest[0].advantage == 0, "the last hit's value replaces it, and even is a number");
	// A second contact of the same move (a multi-hit move) recalculates from its own reaction.
	sample.applied_contact(0, contact::block, 538);
	sample.commit_reading(1, 207, 539, 1, free_on(22), false);
	check(sample.latest[0].advantage == 1 && sample.latest[0].reaction == 207u, "another hit of the same move takes over");
}

PBD_TEST(PbdPracticeAdvantage, AContactWithoutAReadableReactionHasNoAdvantage)
{
	using namespace pbd::practice::frames;
	calculator sample;
	sample.commit_reading(0, 102, 300, 1, free_on(46), true);
	sample.applied_contact(0, contact::hit, 314);
	sample.commit_reading(1, 203, 315, 1, {}, false);
	check(sample.latest[0].contacted && sample.latest[0].outcome == contact::hit && !sample.latest[0].advantage,
		"a reaction that ends on the floor leaves the value unavailable");
	sample.commit_reading(0, 103, 400, 1, free_on(26), true);
	sample.applied_contact(0, contact::unavailable, 409);
	sample.commit_reading(1, 204, 410, 1, free_on(25), false);
	check(sample.latest[0].contacted && !sample.latest[0].advantage, "a juggle or other unread contact leaves the value unavailable");
	sample.commit_reading(0, 106, 600, 1, free_on(26), true);
	sample.applied_contact(0, contact::block, 609);
	sample.commit_reading(1, 208, 612, 1, free_on(19), false);
	check(!sample.latest[0].advantage, "a commit too long after the contact is not the reaction");
	sample.commit_reading(0, 108, 800, 1, free_on(26), true);
	sample.applied_contact(0, contact::block, 809);
	sample.commit_reading(0, 109, 809, 1, free_on(30), true);
	sample.commit_reading(1, 210, 810, 1, free_on(19), false);
	check(sample.latest[0].move == 109u && !sample.latest[0].contacted && !sample.latest[0].advantage,
		"an attack that starts before the reaction drops the earlier contact");
	sample.commit_reading(0, 110, 900, 1, free_on(26), true);
	sample.commit_reading(0, 111, 905, 1, free_on(20), false);
	sample.applied_contact(0, contact::block, 909);
	sample.commit_reading(1, 211, 910, 1, free_on(19), false);
	check(sample.latest[0].contacted && !sample.latest[0].advantage, "a contact from a move other than the shown attack has no number");
	sample.commit_reading(0, 112, 1000, 1, {}, true);
	sample.applied_contact(0, contact::block, 1009);
	sample.commit_reading(1, 212, 1010, 1, free_on(19), false);
	check(!sample.latest[0].advantage, "an attack without readable recovery has no number");
}

PBD_TEST(PbdPracticeAdvantage, EachSideHasItsOwnResultUntilARestart)
{
	using namespace pbd::practice::frames;
	calculator sample;
	sample.commit_reading(0, 950, 1100, 1, free_on(1), false);
	sample.commit_reading(1, 300, 1100, 1, free_on(26), true);
	sample.applied_contact(1, contact::hit, 1109);
	sample.commit_reading(0, 301, 1110, 1, free_on(25), false);
	check(sample.latest[1].advantage == 9 && !sample.latest[0].contacted && !sample.latest[0].move, "the dummy's attacks publish on its own side");
	sample.reset();
	check(!sample.latest[0].move && !sample.latest[1].advantage, "a restart clears both sides");
}

PBD_TEST(PbdPracticeAdvantage, ACancelBeforeTheFirstFreeFrameChangesTheAdvantage)
{
	using namespace pbd::practice::frames;
	calculator sample;
	// A cancel: blocked at -10 (attack free at cursor 40 = frame 139, reaction free at its cursor 18 = frame 129), then on
	// frame 115 the attacker enters a sway (a new move free at its own cursor 3 = frame 117) and the advantage follows: +12.
	sample.commit_reading(0, 120, 100, 1, free_on(40), true, 12);
	sample.applied_contact(0, contact::block, 111);
	sample.commit_reading(1, 220, 112, 1, free_on(18), false);
	check(sample.latest[0].advantage == -10 && sample.latest[0].attacker_ready == 139, "the move's own recovery first");
	sample.commit_reading(0, 121, 115, 1, free_on(3), false);
	check(sample.latest[0].advantage == 12 && sample.latest[0].attacker_ready == 117 && sample.latest[0].move == 120u,
		"a cancel before the first free frame recalculates from the new move, and the attack stays the one shown");
	sample.commit_reading(0, 122, 150, 1, free_on(1), false);
	check(sample.latest[0].advantage == 12, "a move after the first free frame is a new action and changes nothing");
}

PBD_TEST(PbdPracticeAdvantage, AWhiffShowsOnceTheActiveFramesEnd)
{
	using namespace pbd::practice::frames;
	calculator sample;
	// Whiff: last active cursor 12 (frame 211), free at cursor 40 (frame 239): -29, as a last active frame that is also
	// the free one gives -1.
	sample.commit_reading(0, 130, 200, 1, free_on(40), true, 12);
	sample.boundary(210);
	check(!sample.latest[0].whiff, "nothing while the attack can still connect");
	sample.boundary(212);
	check(sample.latest[0].whiff == -29 && !sample.latest[0].contacted, "after the last active frame the whiff recovery shows");
	sample.commit_reading(0, 131, 215, 1, free_on(5), false);
	check(sample.latest[0].whiff == -9, "a cancel out of the whiff's recovery recalculates it too");
}

PBD_TEST(PbdPracticeAdvantage, AnInterruptedAttackIsNoWhiff)
{
	using namespace pbd::practice::frames;
	calculator sample;
	// The dummy hit in the middle of its own attack: its attack shows no whiff and its reaction is not a cancel.
	sample.commit_reading(1, 140, 300, 1, free_on(40), true, 14);
	sample.commit_reading(0, 141, 302, 1, free_on(26), true, 10);
	sample.applied_contact(0, contact::hit, 305);
	sample.commit_reading(1, 240, 306, 1, free_on(30), false);
	sample.boundary(330);
	check(!sample.latest[1].whiff && !sample.latest[1].advantage && sample.latest[0].advantage,
		"an interrupted attack has no whiff, and the hit that interrupted it has its advantage");
}

PBD_TEST(PbdPracticeAdvantage, AStringKeepsItsFirstHitsStartup)
{
	using namespace pbd::practice::frames;
	calculator sample;
	// A string (b+2,2: 15 then 17) or a two-hit move (b+1+4) keeps its first hit's startup; the last hit gives the result.
	sample.commit_reading(0, 150, 400, 1, free_on(30), true, 16, 15);
	check(sample.latest[0].startup == 15u, "the first hit's startup");
	sample.commit_reading(0, 151, 418, 1, free_on(35), true, 18, 17);
	check(sample.latest[0].startup == 15u && sample.latest[0].move == 151u, "a hit entered before the first can act again keeps the first startup");
	sample.applied_contact(0, contact::block, 435);
	sample.commit_reading(1, 250, 436, 1, free_on(20), false);
	check(sample.latest[0].advantage == 3, "the last hit's contact gives the result");
	sample.commit_reading(0, 152, 470, 1, free_on(30), true, 12, 12);
	check(sample.latest[0].startup == 12u && !sample.latest[0].advantage, "an attack after the first free frame is a new move");
}

PBD_TEST(PbdPracticeAdvantage, AHitWithoutAPlainAdvantageShowsItsLabel)
{
	using namespace pbd::practice::frames;
	calculator sample;
	// A launcher: the reaction ends on the floor, so the result is its label with no number.
	sample.commit_reading(1, 900, 20, 1, free_on(1), false);
	sample.commit_reading(0, 100, 39, 1, free_on(40), true, 16, 15);
	sample.applied_contact(0, contact::hit, 54, outcome_label::launch);
	sample.commit_reading(1, 200, 55, 1, {}, false);
	check(sample.latest[0].label == outcome_label::launch && !sample.latest[0].advantage && sample.latest[0].startup == 15u,
		"a launch has its label and its startup");
	// A juggle hit of a string: its own label, and the string keeps the first hit's startup.
	sample.commit_reading(0, 101, 70, 1, free_on(40), true, 12, 11);
	sample.applied_contact(0, contact::unavailable, 80, outcome_label::juggle);
	check(sample.latest[0].label == outcome_label::juggle && sample.latest[0].contacted && sample.latest[0].startup == 15u,
		"a juggle hit is Juggle and keeps the first hit's startup");
	// Carried into the wall: the wall reaction makes it Wall.
	sample.commit_reading(1, 201, 85, 1, {}, false, {}, {}, true);
	check(sample.latest[0].label == outcome_label::wall && !sample.latest[0].advantage, "a wall reaction makes it Wall");
}

PBD_TEST(PbdPracticeAdvantage, AWallReactionReplacesTheAdvantage)
{
	using namespace pbd::practice::frames;
	calculator sample;
	// A standing hit near the wall: the wall branch replaces the number it had.
	sample.commit_reading(0, 102, 200, 1, free_on(26), true);
	sample.applied_contact(0, contact::hit, 209, outcome_label::none);
	sample.commit_reading(1, 202, 210, 1, free_on(25), false);
	check(sample.latest[0].advantage == 9 && sample.latest[0].label == outcome_label::none, "a plain hit has its number");
	sample.commit_reading(1, 203, 212, 1, free_on(30), false, {}, {}, true);
	check(sample.latest[0].label == outcome_label::wall && !sample.latest[0].advantage, "a wall branch replaces the number");
	// After the fighter attacks again, a wall move is no longer part of the earlier hit.
	sample.commit_reading(0, 103, 300, 1, free_on(26), true);
	sample.applied_contact(0, contact::hit, 309, outcome_label::none);
	sample.commit_reading(1, 204, 310, 1, free_on(25), false);
	sample.commit_reading(1, 205, 340, 1, free_on(30), true);
	sample.commit_reading(1, 206, 360, 1, free_on(30), false, {}, {}, true);
	check(sample.latest[0].advantage == 9 && sample.latest[0].label == outcome_label::none, "a wall move after its own attack is not the hit's");
}

PBD_TEST(PbdPracticeAdvantage, AConnectedThrowIsAThrowAndNoWhiff)
{
	using namespace pbd::practice::frames;
	calculator sample;
	// A throw: entering the thrower's half of the throw is the connection.
	sample.commit_reading(0, 110, 400, 1, free_on(40), true, 12, 12);
	sample.commit_reading(0, 111, 410, 1, {}, true);
	sample.throw_connected(0);
	check(sample.latest[0].label == outcome_label::throw_hit && sample.latest[0].contacted && sample.latest[0].startup == 12u,
		"a connected throw is Throw with the grab's startup");
	sample.boundary(500);
	check(!sample.latest[0].whiff, "a connected throw has no whiff");
	sample.commit_reading(0, 112, 600, 1, free_on(26), true);
	check(sample.latest[0].label == outcome_label::none && !sample.latest[0].contacted, "the next attack clears the label");
}

PBD_TEST(PbdPracticeAdvantage, AReactionsReadingNamesTheContact)
{
	using namespace pbd::practice::frames;
	// Reaction readings: a standing hit reaction (flags 0x842, ends standing), a launch (0x7402, lands 52/51), a knockdown
	// (0x7402, lands 38/37), a sweep (0x7402, 25/24), a slow collapse (0x7402, 80/81), a reaction on the ground (0x6084), a
	// wall reaction (0x1007402) and a juggle in the air (0x7402) or on the floor (0x6084).
	const auto hit = [](std::uint32_t flags, std::uint32_t landing = 0, std::uint32_t landed = 0, bool plain = false)
	{
		contact_reading at;
		at.attacker_level = 0x217;
		at.defender_flags = 0x1952;
		at.reaction_flags = flags;
		at.reaction_landing = landing;
		at.reaction_landed = landed;
		at.reaction_plain = plain;
		return at;
	};
	check(classify(contact::hit, hit(0x842, 0, 0, true)) == outcome_label::none, "a standing reaction has a plain number");
	check(classify(contact::hit, hit(0x7402, 52, 51)) == outcome_label::launch, "a long fall through the air is a launch");
	check(classify(contact::hit, hit(0x7402, 38, 37)) == outcome_label::knockdown, "a short fall is a knockdown");
	check(classify(contact::hit, hit(0x7402, 25, 24)) == outcome_label::knockdown, "a sweep is a knockdown");
	check(classify(contact::hit, hit(0x7402, 80, 81)) == outcome_label::knockdown, "a reaction that is not a plain fall is a knockdown");
	check(classify(contact::hit, hit(0x7402, 30, 29, true)) == outcome_label::none, "a pop-up that lands standing keeps its number");
	check(classify(contact::hit, hit(0x6084)) == outcome_label::knockdown, "a reaction lying on the floor is a knockdown");
	check(classify(contact::hit, hit(0x1007402, 255, 15)) == outcome_label::wall, "a wall reaction is Wall");
	check(classify(contact::block, hit(0x7402, 52, 51)) == outcome_label::none, "a block has no label");
	auto air = hit(0x7402, 38, 37);
	air.defender_flags = 0x7402;
	check(classify(contact::unavailable, air) == outcome_label::juggle, "a hit on a fighter in the air is a juggle");
	air.defender_flags = 0x6084;
	check(classify(contact::unavailable, air) == outcome_label::knockdown, "a hit on a fighter lying down keeps them down");
	auto thrown = hit(0x6084);
	thrown.attacker_level = 0xa00;
	check(classify(contact::hit, thrown) == outcome_label::throw_hit, "the thrower's half of a throw makes it a throw");
	check(classify(contact::hit, contact_reading{}) == outcome_label::none, "an unread reaction has no label");
}

namespace
{
	using namespace pbd::practice::frames;
	using pbd::test::check;

	readiness_reading ready_on(std::uint32_t cursor, ready_state state = ready_state::stand)
	{
		readiness_reading out;
		out.free = cursor;
		out.state = state;
		return out;
	}
} // namespace

// The dummy's attack is blocked at -14; the player answers with a throw, which has no contact of its own. The dummy enters
// the thrown half before its attack would have recovered.
PBD_TEST(PbdPracticeStruck, AThrowPunishKeepsTheBlockedAttacksNumber)
{
	calculator sample;
	sample.commit_reading(1, 120, 100, 1, ready_on(45), true, 16, 15);
	sample.applied_contact(1, contact::block, 114);
	sample.commit_reading(0, 220, 115, 1, ready_on(16), false);
	check(sample.latest[1].advantage == -14, "the block reads -14");
	sample.commit_reading(0, 300, 131, 1, ready_on(20), true, 12, 12);
	sample.commit_reading(0, 301, 143, 1, ready_on(100), true);
	sample.throw_connected(0);
	sample.commit_reading(1, 302, 143, 1, ready_on(120, ready_state::down), false);
	check(sample.displayed()[1].advantage == -14, "the throw does not change what the blocked attack was");
}

// The dummy whiffs a slow attack, is jabbed, and stands again before the attack would have recovered.
PBD_TEST(PbdPracticeStruck, AWhiffPunishKeepsTheWhiffsNumber)
{
	calculator sample;
	sample.commit_reading(1, 130, 100, 1, ready_on(70), true, 20, 18);
	sample.commit_reading(0, 100, 112, 1, ready_on(27), true, 11, 10);
	sample.boundary(120);
	check(sample.latest[1].whiff == -51, "the whiff reads -51");
	sample.applied_contact(0, contact::hit, 121);
	sample.commit_reading(1, 230, 122, 1, ready_on(25), false);
	check(sample.latest[1].whiff == -51, "the reaction itself changes nothing");
	sample.commit_reading(1, 1, 147, 1, ready_on(1), false);
	check(sample.displayed()[1].whiff == -51, "standing up from the jab is no cancel of the whiffed attack");
}

// The same whiff, hit while the dummy reads as airborne: the contact kind is unavailable.
PBD_TEST(PbdPracticeStruck, AnAirborneHitKeepsTheWhiffsNumber)
{
	calculator sample;
	sample.commit_reading(1, 130, 100, 1, ready_on(50), true, 20, 18);
	sample.commit_reading(0, 100, 115, 1, ready_on(27), true, 11, 10);
	sample.boundary(121);
	const auto shown = sample.latest[1].whiff;
	check(shown.has_value());
	sample.applied_contact(0, contact::unavailable, 124, outcome_label::juggle);
	sample.commit_reading(1, 231, 125, 1, ready_on(110, ready_state::down), false);
	check(sample.displayed()[1].whiff == shown, "the fall is not the attack's recovery");
}
