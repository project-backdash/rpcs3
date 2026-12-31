#include "pbd_test.h"
#include "Emu/PBD/core/input/pbd_input_taps.h"

#include "Emu/PBD/core/display/pbd_game_overlay_model.h"
#include "Emu/PBD/core/practice/pbd_practice_match_prompt.h"

using pbd::test::check;

namespace
{
	// The question of a found match: Accept and Decline, fifteen seconds.
	pbd::game_overlay::snapshot match_question()
	{
		pbd::game_overlay::snapshot panel;
		panel.kind = pbd::game_overlay::panel_kind::prompt;
		panel.row_count = 2;
		panel.timer = {true, 16000, 15000};
		return panel;
	}
} // namespace

PBD_TEST(PbdPracticeMatchPrompt, OnlyTheTimedMatchQuestionInterruptsPractice)
{
	using pbd::practice::match_prompt::interrupts;
	auto panel = match_question();
	check(interrupts(panel, true, false), "the question of a found match interrupts the fight");
	check(!interrupts(panel, false, false), "outside local Practice nothing is interrupted");
	check(!interrupts(panel, true, true), "a match with another PC is never interrupted");
	panel.practice = true;
	check(!interrupts(panel, true, false), "a question Practice asks itself is not a match's");
	panel = match_question();
	panel.kind = pbd::game_overlay::panel_kind::menu;
	check(!interrupts(panel, true, false), "a menu is no question");
	panel = match_question();
	panel.row_count = 3;
	check(!interrupts(panel, true, false), "a match is accepted or declined, two rows");
	panel = match_question();
	panel.timer.total_ms = 60000;
	check(!interrupts(panel, true, false), "a match question gives fifteen seconds");
	panel = match_question();
	panel.timer.present = false;
	check(!interrupts(panel, true, false), "a question without a deadline is not a match's");
}

PBD_TEST(PbdPracticeMatchPrompt, TheQuestionEndsAtItsDeadline)
{
	using pbd::practice::match_prompt::expired;
	auto panel = match_question();
	check(!expired(panel, 15999), "open until its deadline");
	check(expired(panel, 16000) && expired(panel, 16001), "over from its deadline on");
	panel.timer.present = false;
	check(!expired(panel, 16001), "without a deadline it never ends by itself");
}

PBD_TEST(PbdPracticeMatchPrompt, AButtonHeldWhenTheCardOpensDoesNotAnswerIt)
{
	// The press present when the card opens cannot answer it or reach either Practice port.
	const auto held = pbd::game_overlay::read_claim(true, 0x0040, true, false);
	check(held.claimed && !held.navigate, "the card claims the held button and does not act on it");
	check(pbd::game_overlay::blanks_executed_port(held.claimed, false, true), "the fight reads nothing meanwhile");
	const auto release = pbd::game_overlay::read_claim(held.ignore_until_release, 0, true, false);
	check(!release.navigate, "the release is no answer");
	const auto answer = pbd::game_overlay::read_claim(release.ignore_until_release, 0x0040, true, false);
	check(answer.navigate && answer.claimed, "the next press answers");
	const auto closing = pbd::game_overlay::read_claim(true, 0x0040, false, false);
	check(closing.claimed && !closing.navigate, "a press that closed the card stays out of the fight until its release");
}

PBD_TEST(PbdPracticeMatchPrompt, AReleasedAnswerOnExpiryDoesNotReachPractice)
{
	using namespace pbd::input_taps;
	tap_buffer pad;
	const auto drain = [&] { pad.read(reader::practice, 16000000); };
	pad.sample(0, 15970000);
	pad.sample(0x40, 15980000);
	pad.sample(0, 15990000);
	check(pad.peek(reader::practice, 16000000) == 0x40);
	const auto closed = pbd::game_overlay::read_claim(true, 0, false, false);
	pbd::practice::match_prompt::release_pad(true, closed, drain);
	check(!pad.read(reader::practice, 16000000));
	pad.sample(0x40, 16010000);
	pad.sample(0, 16020000);
	pbd::practice::match_prompt::release_pad(false, closed, drain);
	check(pad.read(reader::practice, 16020000) == 0x40);
}
