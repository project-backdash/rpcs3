#include "pbd_test.h"

#include "Emu/PBD/core/replay/pbd_match_recording.h"

using pbd::test::check;

using namespace pbd::match_recording;

static events at(lifecycle& capture, u32 boundary, phase p, u32 left = 0, u32 right = 0, bool result = false,
	winner outcome = winner::none)
{
	return capture.observe({boundary, p, true, false, result, left, right, outcome});
}

// A match of one round, up to its fight.
static void play_to_fight(lifecycle& capture)
{
	capture.begin(1, 0, 0, 1, true);
	at(capture, 0, phase::vs);
	at(capture, 1, phase::character_intro);
	at(capture, 2, phase::round_intro);
	at(capture, 3, phase::fight);
}

PBD_TEST(PbdMatchRecording, EveryRoundAndTheResultAreRecorded)
{
	lifecycle capture;
	check(capture.begin(2, 1000, 400, 3, true).values[0].type == kind::clean_start);
	check(at(capture, 1000, phase::loading).count == 0);
	check(at(capture, 1010, phase::vs).values[0].boundary == 1010);
	check(at(capture, 1011, phase::vs).count == 0);
	check(at(capture, 1100, phase::character_intro).values[0].type == kind::intro);
	u32 boundary = 1500;
	u32 left = 0, right = 0;
	for (u32 round = 1; round <= 4; ++round)
	{
		const auto start = at(capture, boundary, phase::round_intro);
		check(start.count == 1 && start.values[0].type == kind::round_start && start.values[0].round == round);
		const u32 fight = boundary + round * 7; // Native transitions can have different intro lengths.
		const auto fighting = at(capture, fight, phase::fight);
		check(fighting.count == 1 && fighting.values[0].type == kind::round_fight && fighting.values[0].boundary == fight);
		check(at(capture, fight + 1, phase::fight).count == 0);
		if (round == 2)
			++right;
		else
			++left;
		const auto ended = at(capture, fight + 2, phase::round_result, left, right, true);
		check(ended.count == 1 && ended.values[0].boundary == fight + 1 && ended.values[0].type == kind::round_end);
		boundary = fight + 100;
	}
	const auto end = at(capture, boundary, phase::match_end, 3, 1, true, winner::left);
	check(end.count == 1 && end.values[0].type == kind::match_end && capture.complete());
	check(end.values[0].score_left == 3 && end.values[0].score_right == 1);
}

// Rounds stand 1-2 when a double K.O. raises both counts in one update, to 2-3. The right side alone has the three rounds
// to win: an end naming it is the result, and the same end read as a draw, a left win or no winner is refused.
PBD_TEST(PbdMatchRecording, ADoubleKnockoutAtMatchPointNamesTheSideWithTheRoundsToWin)
{
	for (const winner claimed : {winner::right, winner::draw, winner::left, winner::none})
	{
		lifecycle capture;
		check(capture.begin(3, 14725, 0, 3, true).refused == refusal::none);
		check(at(capture, 14725, phase::vs).count == 1 && at(capture, 14800, phase::character_intro).count == 1);
		const std::array<std::array<u32, 2>, 4> scores{{{0, 1}, {1, 1}, {1, 2}, {2, 3}}};
		const std::array<u32, 4> results{16000, 18000, 20000, 22327};
		for (u32 round = 0; round < scores.size(); ++round)
		{
			check(at(capture, results[round] - 300, phase::round_intro).values[0].type == kind::round_start);
			check(at(capture, results[round] - 200, phase::fight).values[0].type == kind::round_fight);
			const auto ended = at(capture, results[round], phase::round_result, scores[round][0], scores[round][1], true);
			check(ended.refused == refusal::none && ended.count == 1 && ended.values[0].type == kind::round_end);
		}
		check(capture.match_decided() && !capture.round_wins());
		const auto end = at(capture, 22500, phase::match_end, 2, 3, true, claimed);
		if (claimed == winner::right)
			check(end.count == 1 && end.values[0].outcome == winner::right && end.values[0].score_left == 2 &&
				  end.values[0].score_right == 3 && capture.complete());
		else
			check(end.refused == refusal::outcome_invalid && !capture.complete());
	}
}

PBD_TEST(PbdMatchRecording, ScenesAndPendingStatesNameThePhase)
{
	check(classify(8, 999, false).value == phase::vs);
	check(classify(17, 1, false).value == phase::character_intro);
	check(classify(17, 2, false).value == phase::character_intro);
	check(classify(17, 4, false).value == phase::round_intro);
	check(classify(17, 5, false).value == phase::fight);
	check(classify(17, 6, false).value == phase::round_result);
	check(classify(16, 0, true).value == phase::round_result);
	check(!classify(17, 39, false).verified);
}

PBD_TEST(PbdMatchRecording, AMissingLoadPhaseOrRoundIsRefused)
{
	// The recording started late, lost the VS phase or reached the fight without seeing its round start.
	lifecycle capture;
	check(capture.begin(1, 0, 0, 3, false).refused == refusal::clean_load_missing);
	capture.begin(1, 0, 0, 3, true);
	check(capture.observe({0, phase::vs, false}).refused == refusal::phase_unverified);
	capture.begin(1, 0, 0, 3, true);
	at(capture, 0, phase::vs);
	at(capture, 1, phase::character_intro);
	check(at(capture, 2, phase::fight).refused == refusal::round_order);
	check(!capture.complete());
}

PBD_TEST(PbdMatchRecording, AnUnknownPhaseIsRefused)
{
	// No supported game phase produces this value. A corrupt sample must not stand in for a round.
	lifecycle capture;
	capture.begin(1, 0, 0, 1, true);
	check(at(capture, 0, static_cast<phase>(255)).refused == refusal::phase_unverified);
}

PBD_TEST(PbdMatchRecording, AMatchMayEndAtTheLastTick)
{
	lifecycle capture;
	play_to_fight(capture);
	at(capture, 4, phase::round_result, 1, 0, true);
	check(at(capture, max_ticks, phase::match_end, 1, 0, true, winner::left).count == 1);
	check(capture.complete());
}

PBD_TEST(PbdMatchRecording, AReplayedBoundaryIsIgnoredAndADoubleKnockoutDrawsTheMatch)
{
	lifecycle capture;
	play_to_fight(capture);
	const auto ignored = capture.observe({1, phase::vs, true, true});
	check(ignored.count == 0 && capture.active());
	// A drawn round raises both counts in one update; both at the rounds to win is a drawn match.
	const auto result = at(capture, 4, phase::round_result, 1, 1, true);
	check(result.count == 1 && result.refused == refusal::none);
	check(at(capture, 5, phase::match_end, 1, 1, true, winner::draw).count == 1);
	check(capture.complete());
}

PBD_TEST(PbdMatchRecording, AClosedRoundWithoutAResultIsRefused)
{
	lifecycle capture;
	play_to_fight(capture);
	// A closed round that raised neither count has no result.
	check(at(capture, 4, phase::round_result, 0, 0, true).refused == refusal::outcome_invalid);
	check(!capture.complete());
}

PBD_TEST(PbdMatchRecording, ARoundResultThatCannotBeReadAtFirstIsTakenFromALaterUpdate)
{
	lifecycle capture;
	play_to_fight(capture);
	const auto unread = at(capture, 4, phase::round_result);
	check(unread.refused == refusal::none && unread.count == 0 && capture.active() && capture.may_be_decided() && !capture.round_wins());
	const auto read = at(capture, 5, phase::round_result, 1, 0, true);
	check(read.count == 1 && read.values[0].type == kind::round_end && read.values[0].round == 1 && read.values[0].boundary == 3 &&
		  capture.match_decided() && !capture.round_lost());
	check(at(capture, 6, phase::match_end, 1, 0, true, winner::left).count == 1 && capture.complete());
}

PBD_TEST(PbdMatchRecording, AnUnreadRoundIsScoredAtTheNextRoundAndTwoAtOnceLoseOneRow)
{
	for (const bool through_next_round : {false, true})
	{
		lifecycle capture;
		capture.begin(1, 0, 0, 3, true);
		at(capture, 0, phase::vs);
		at(capture, 1, phase::character_intro);
		at(capture, 2, phase::round_intro);
		at(capture, 3, phase::fight);
		check(at(capture, 4, phase::round_result).refused == refusal::none);
		if (!through_next_round)
		{
			const auto next = at(capture, 5, phase::round_intro, 0, 1, true);
			check(next.count == 2 && next.values[0].type == kind::round_end && next.values[0].round == 1 && next.values[1].round == 2);
			continue;
		}
		check(at(capture, 5, phase::round_intro).count == 1);
		check(at(capture, 6, phase::fight).count == 1);
		const auto both = at(capture, 7, phase::round_result, 1, 1, true);
		check(both.refused == refusal::none && both.count == 1 && both.values[0].round == 2 && capture.round_lost());
	}
}

PBD_TEST(PbdMatchRecording, TheConfirmedRoundsDecideAMatchWhoseEndCannotBeReadAndAContradictionIsRefused)
{
	for (const int variant : {0, 1, 2, 3, 4})
	{
		lifecycle capture;
		play_to_fight(capture);
		at(capture, 4, phase::round_result, 1, 0, variant != 4);
		// Unread; unread with a winner that disagrees; a read score that disagrees; a round that never was read.
		const auto end = variant == 0 ? at(capture, 5, phase::match_end) :
		                 variant == 1 ? at(capture, 5, phase::match_end, 0, 0, false, winner::left) :
		                 variant == 2 ? at(capture, 5, phase::match_end, 0, 0, false, winner::right) :
		                 variant == 3 ? at(capture, 5, phase::match_end, 0, 1, true, winner::right) :
		                                at(capture, 5, phase::match_end, 0, 0, false, winner::left);
		if (variant < 2)
			check(capture.complete() && end.values[0].outcome == winner::left && end.values[0].score_left == 1);
		else
			check(!capture.complete() && end.refused == (variant == 2    ? refusal::outcome_invalid :
															variant == 3 ? refusal::score_invalid :
																		   refusal::result_unverified));
	}
}

PBD_TEST(PbdMatchRecording, AnUnreadWinnerCannotHideAContradictoryScore)
{
	for (const bool agrees : {false, true})
	{
		lifecycle capture;
		play_to_fight(capture);
		at(capture, 4, phase::round_result, 1, 0, true);
		observation exit{5, phase::match_end, true, false, true, agrees ? 1u : 0u, agrees ? 0u : 1u};
		exit.missing_winner();
		check(capture.observe(exit).refused == (agrees ? refusal::none : refusal::score_invalid));
		check(capture.complete() == agrees);
	}
}
