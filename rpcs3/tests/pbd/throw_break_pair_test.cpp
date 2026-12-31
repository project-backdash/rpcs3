// One hold played by two PCs over a lossy link: both end in the same state, with each escape at its chosen timing.
#include "throw_break_link.h"

using namespace throw_fixture;

PBD_TEST(PbdThrowBreakPair, BothPcsAgreeOnAThrowBreak)
{
	// The thrower grabs with 1+3 on tick 40, so the hold starts at 41; the held player breaks with 1 at frame 1, 8 or 15 of
	// the 1..15 window (sf 15) while turning the stick, which the thrower does all along.
	const world w = throw_world({{1, 15, 15, break_class::one}});
	pair_case p;
	p.w = &w;
	p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
	p.ticks = 280;
	p.lockstep_from = 260;
	p.thrower_words = words_with(320, {{40, one | three, 1}}, 5, 300, 6);
	u32 read_ahead = 0;
	for (const u32 k : {0u, 7u, 14u})
	{
		p.held_words = words_with(320, {{41 + k, one, 1}}, 30, 70, 3);
		std::vector<std::pair<u32, int>> offline;
		read_ahead += play_pairs(p, &offline);
		check(offline == std::vector<std::pair<u32, int>>{{41, 1}, {56, 2}}, "offline: the break, at frame 15");
	}
	// Pressed at frame 16 the throw is not broken, and the stretch after the fight starts inside the hold: every lockstep
	// tick of the window waits for the words the held fighter read ahead.
	p.held_words = words_with(320, {{56, one, 1}}, 30, 250, 3);
	p.lockstep_from = 50;
	std::vector<std::pair<u32, int>> offline;
	read_ahead += play_pairs(p, &offline);
	check(offline == std::vector<std::pair<u32, int>>{{41, 1}, {241, 3}}, "offline: thrown at frame 200");
	check(read_ahead, "the thrower's PC corrected words the held fighter read ahead");
}

PBD_TEST(PbdThrowBreakPair, BothPcsAgreeOnAnEscapeFromAFollowUpHold)
{
	// The grab puts the held fighter in hold A: 3 in frames 1..11 escapes, and a wrong button first locks it out.
	const world w = follow_up_holds_world();
	pair_case p;
	p.w = &w;
	p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
	p.ticks = 140;
	p.lockstep_from = 120;
	p.thrower_words = words_with(160, {{40, one | three, 1}}, 5, 140, 5);
	u32 read_ahead = 0;
	const std::vector<std::pair<std::vector<press>, int>> plays{{{{43, three, 1}}, 4}, {{{51, three, 2}}, 4}, {{{43, one, 1}, {45, three, 1}}, 5}};
	for (const auto& [presses, last] : plays)
	{
		p.held_words = words_with(160, presses, 30, 70, 3);
		std::vector<std::pair<u32, int>> offline;
		read_ahead += play_pairs(p, &offline);
		check(!offline.empty() && offline.back().second == last, "offline: escaped, or locked out and thrown");
	}
	check(read_ahead, "the thrower's PC corrected words the held fighter read ahead");
}

PBD_TEST(PbdThrowBreakPair, BothPcsAgreeOnAMashFromTheTacklesPunch)
{
	// The thrower's tackle (1+3 on tick 40) runs into its punch at 63, and its 2 on tick 70 puts the held fighter in the
	// arm lock at 71, where 2 four times then 1+2 escapes in 18..65 and six times reverses in 1..60. A mash begun in the
	// punch, which reads nothing, counts its presses there at the normal delay, once.
	const world w = tackle_world(30);
	pair_case p;
	p.w = &w;
	p.delayed = true;
	p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}, {6, held_mask(two), 1, 25, 2, 1}};
	p.ticks = 200;
	p.lockstep_from = 180;
	p.thrower_words = words_with(240, {{40, one | three, 1}, {70, two, 1}}, 5, 200, 7);
	const auto mash = [](std::vector<u32> twos, u32 last)
	{
		std::vector<press> presses;
		for (const u32 at : twos)
			presses.push_back({at, two, 1});
		presses.push_back({last, both, 1});
		return presses;
	};
	u32 read_ahead = 0;
	const std::vector<std::pair<std::vector<press>, int>> plays{
		{mash({95, 98, 101, 104}, 107), 4}, {mash({80, 83, 86, 89, 92, 95}, 98), 5}, {mash({62, 65, 85, 88}, 91), 4}};
	for (const auto& [presses, last] : plays)
	{
		p.held_words = words_with(240, presses, 30, 120, 4);
		std::vector<std::pair<u32, int>> offline;
		read_ahead += play_pairs(p, &offline);
		check(offline.size() == 4 && offline[2] == std::pair<u32, int>{71, 2} && offline.back().second == last, "offline: the lock, then the mash");
	}
	check(!read_ahead, "mashes need no early words");
}

PBD_TEST(PbdThrowBreakPair, BothPcsAgreeInAMount)
{
	// The mount reads 1, 2 and the stick in frames 30..250, all at the same delay on the
	// thrower's PC. The thrower's 1 on tick 71 punches (reads nothing) and returns to the mount's frame 100.
	const world w = mount_world();
	pair_case p;
	p.w = &w;
	p.delayed = true;
	p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}, {1, held_mask(one), 20, 90, 4, 1}};
	p.ticks = 300;
	p.lockstep_from = 285;
	p.thrower_words = words_with(340, {{40, one | three, 1}, {71, one, 1}}, 5, 320, 9);
	u32 read_ahead = 0;
	struct play
	{
		std::vector<press> presses;
		u32 turns_until;
		int last;
	};
	const std::vector<play> plays{
		{{}, 300, 3}, // thrown at frame 255
		// The player holds back and presses 1+2 at frame 216.
		{{{195, pad_back, 7}, {200, both, 1}}, 190, 2},
		{{{150, two, 1}, {153, two, 1}, {156, two, 1}, {159, two, 1}, {162, both, 1}}, 300, 2}, // the mash
	};
	for (const play& each : plays)
	{
		p.held_words = words_with(340, each.presses, 30, each.turns_until, 4);
		std::vector<std::pair<u32, int>> offline;
		read_ahead += play_pairs(p, &offline);
		check(offline.size() == 4 && offline[2] == std::pair<u32, int>{84, 1} && offline.back().second == each.last,
			"offline: the punch, back in the mount, then the escape or the throw");
	}
	check(!read_ahead, "the direction and sequence use ordinary confirmation");
}

PBD_TEST(PbdThrowBreakPair, BothPcsAgreeOnTheLiftsJustFrameBlock)
{
	// The thrower's u/f+1+2 (1+3 here) on tick 40, then d/f+2 (2) on tick 60: the held fighter holds back at frames 29..30
	// of the follow-up hold, or turns the stick early and is locked out.
	const world w = lift_world(true);
	pair_case p;
	p.w = &w;
	p.delayed = true;
	p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}, {1, held_mask(two), 15, 65, 3, 1}};
	p.ticks = 160;
	p.lockstep_from = 140;
	p.thrower_words = words_with(200, {{40, one | three, 1}, {60, two, 1}}, 5, 160, 5);
	u32 read_ahead = 0;
	const std::vector<std::pair<std::vector<press>, int>> plays{
		{{{90, pad_back, 2}}, 5}, {{{80, pad_back, 1}}, 4}, {{{88, pad_back, 3}}, 4}};
	for (const auto& [presses, last] : plays)
	{
		p.held_words = words_with(200, presses);
		std::vector<std::pair<u32, int>> offline;
		read_ahead += play_pairs(p, &offline);
		check(!offline.empty() && offline.back().second == last, "offline: blocked at frame 29, or locked out");
	}
	check(!read_ahead, "the stick never needs correction ahead of its normal tick");
}

PBD_TEST(PbdThrowBreakPair, BothPcsAgreeOnAMashIntoTheArmLock)
{
	// The mash begun in the mount uses ordinary history into the arm lock. Both PCs agree at every
	// confirmed tick, and the reversal keeps the input delay.
	const world w = mount_chain_world();
	std::vector<std::pair<u32, int>> offline;
	auto p = mount_chain_case(w);
	p.delayed = true;
	const u32 read_ahead = play_pairs(p, &offline);
	check(offline == std::vector<std::pair<u32, int>>{{41, 1}, {85, 2}, {91, 6}}, "offline: the mount, the lock, the reversal");
	check(!read_ahead, "mashes need no early words");
}

PBD_TEST(PbdThrowBreakPair, TwoPcsNeedReadAheadConfirmation)
{
	// Confirming as if no row read ahead, the thrower's PC keeps predicted words of the held player's that it never
	// corrects, and the two PCs part.
	const world w = throw_world({{30, 190, 200, break_class::one}});
	pair_setup s;
	s.c = base_of(w, 300);
	s.c.grab = ~0u;
	s.c.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
	s.c.hooks = hook::rule;
	s.c.port = 1;
	s.c.actor = side_1;
	s.delay = 3;
	s.samples[1] = words_with(340, {{140, two, 1}, {149, two, 1}, {161, two, 1}, {170, both, 1}});
	s.samples[0] = words_with(340, {{37, one | three, 1}});
	s.link = links[1];
	s.lockstep_from = 285;
	check(!play_pair(s).fault, "the pair as it runs");
	s.confirm_reads_ahead = false;
	check(says(play_pair(s).fault, "the PCs differ at a confirmed tick"), "without the words read ahead in confirmation");
}

PBD_TEST(PbdThrowBreakPair, LockstepRowsRunOnFinalWords)
{
	// A hold that goes on into the stretch after the fight (a throw that KOs, or one that straddles time-up): a lockstep row
	// is final once it runs, so it also waits for the word its remote fighter reads ahead. Without that wait a row runs on a
	// predicted word, which a later correction would run again, or which the segment barrier finds wrong.
	const world w = throw_world({{30, 190, 200, break_class::one}});
	pair_setup s;
	s.c = base_of(w, 300);
	s.c.grab = ~0u;
	s.c.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
	s.c.hooks = hook::rule;
	s.lockstep_from = 120;
	u32 parted = 0;
	for (u16 side = 0; side < 2; ++side)
		for (u32 delay = 1; delay <= 6; ++delay)
			for (u32 link = 0; link < links.size(); ++link)
			{
				s.c.port = side;
				s.c.actor = side ? side_1 : side_0;
				s.delay = delay;
				s.samples[side] = words_with(340, {{140, one, 1}}, 30, 300, 4);
				s.samples[1 - side] = words_with(340, {{40 - delay, one | three, 1}});
				s.link = links[link];
				s.max_prediction = link >= 2 ? 8 : 5;
				s.seed = (u64{side} << 40) ^ (u64{delay} << 32) ^ (u64{link} << 24);
				s.lockstep_waits_ahead = true;
				const pair_result r = play_pair(s);
				const std::string where = " (side " + std::to_string(side) + ", D " + std::to_string(delay) + ", link " + std::to_string(link) + ")";
				check(!r.fault, (r.fault ? r.fault : "") + where);
				s.lockstep_waits_ahead = false;
				parted += play_pair(s).fault != nullptr;
			}
	check(parted, "a lockstep row that runs on a predicted word ahead");
}

PBD_TEST(PbdThrowBreakPair, RoundTransitionAt4191CompletesOverDelayedLink)
{
	// A first-frame escape window opens on the round transition, after the last boundary had no window. At D 1 its
	// source is 4192. One-way transit of 2..3 frames leaves that remote word late even when tick 4191 is already known.
	const world w = throw_world({{1, 15, 15, break_class::one}});
	for (u16 side = 0; side < 2; ++side)
		for (const bool paused : {false, true})
		{
			pair_setup s;
			s.c = base_of(w, 4230);
			s.c.grab = 4191;
			s.c.hooks = hook::rule;
			s.c.port = side;
			s.c.actor = side ? side_1 : side_0;
			if (paused)
				s.c.paused = {4189, 4190};
			s.delay = 1;
			s.lockstep_from = 4180;
			s.link = {2, 1, 0};
			s.samples[side] = words_with(4240, {{4194, one, 1}});
			s.samples[1 - side] = words_with(4240, {});
			const pair_result r = play_pair(s);
			check(!r.fault, r.fault ? r.fault : "");
			check(r.holds, "the link delayed input before lockstep execution");
			check(r.rows[4191][side].use.source == 4192, "the first window used its final source at 4192");
			const auto expected = offline_commits(s.c, s.samples[side], s.samples[1 - side]);
			check(!expected.empty() && expected.back().second == 2 && r.commits[0] == expected && r.commits[1] == expected,
				"both peers complete the throw and escape on the offline ticks");
		}
}

PBD_TEST(PbdThrowBreakPair, AWindowThatOpensInLockstepWaitsForFinalWords)
{
	// A new hold can open after the boundary classified the round as lockstep. Its first window needs final words
	// even when the preceding step had no hold or window. Both PCs wait and then execute identical input and state.
	const world w = throw_world({{1, 15, 15, break_class::one}});
	pair_setup s;
	s.c = base_of(w, 120);
	s.c.grab = ~0u;
	s.c.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
	s.c.hooks = hook::rule;
	s.lockstep_from = 20;
	u32 ran = 0;
	for (u16 side = 0; side < 2; ++side)
		for (u32 delay = 1; delay <= 6; ++delay)
			for (u32 link = 0; link < links.size(); ++link)
			{
				s.c.port = side;
				s.c.actor = side ? side_1 : side_0;
				s.delay = delay;
				s.samples[side] = words_with(160, {{48, one, 1}}, 30, 70, 3);
				s.samples[1 - side] = words_with(160, {{40 - delay, one | three, 1}}, 5, 140, 6);
				s.link = links[link];
				s.seed = (u64{side} << 40) ^ (u64{delay} << 32) ^ (u64{link} << 24) ^ 7;
				const pair_result r = play_pair(s);
				check(!r.fault, std::string(r.fault ? r.fault : "") + " (side " + std::to_string(side) + ", D " +
									std::to_string(delay) + ", link " + std::to_string(link) + ")");
				check(r.holds, "late input holds before execution");
				++ran;
			}
	check(ran == 48, "every pair completed with matching confirmed input and state");
}

PBD_TEST(PbdThrowBreakPair, AWordReadAheadPastTheOtherPcsExitMustArrive)
{
	// The other PC passed the segment barrier first, so its words from there count as neutral here. A row before the barrier
	// whose held fighter read ahead past it ran on a prediction, and the other PC ran its real word: that word must arrive
	// before the row counts as confirmed. Counted as neutral instead, a row can be confirmed on the wrong word and the PCs
	// part silently; waiting for it, the barrier finds the wrong word and ends the match.
	const world w = throw_world({{30, 190, 200, break_class::one}});
	pair_setup s;
	s.c = base_of(w, 200);
	s.c.grab = ~0u;
	s.c.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
	s.c.hooks = hook::rule;
	s.lockstep_from = 200;
	u32 parted = 0;
	for (const bool arrival : {true, false})
		for (u16 side = 0; side < 2; ++side)
			for (u32 delay = 1; delay <= 6; ++delay)
				for (u32 link = 0; link < links.size(); ++link)
				{
					s.read_ahead_needs_arrival = arrival;
					s.c.port = side;
					s.c.actor = side ? side_1 : side_0;
					s.delay = delay;
					s.samples[side] = words_with(260, {{197, one, 40}});
					s.samples[1 - side] = words_with(260, {{40 - delay, one | three, 1}});
					s.link = links[link];
					s.max_prediction = 8;
					s.seed = (u64{side} << 40) ^ (u64{delay} << 32) ^ (u64{link} << 24) ^ 11;
					const pair_result r = play_pair(s);
					const bool silent = says(r.fault, "the PCs differ at a confirmed tick") || says(r.fault, "the PCs read different words ahead") ||
					                    says(r.fault, "a confirmed or published row ran again");
					if (arrival)
						check(!r.fault || says(r.fault, "session_barrier_after_misprediction"),
							(r.fault ? r.fault : "") + std::string(" (side ") + std::to_string(side) + ", D " + std::to_string(delay) + ", link " +
								std::to_string(link) + ")");
					else
						parted += silent;
				}
	check(parted, "a word read ahead past the exit counted as neutral parts the PCs");
}

PBD_TEST(PbdThrowBreakPair, BothSeatsCorrectEachLinkOfTheRopeThrow)
{
	// The four escape shapes of the rope holds. Commit a fresh pair at each link, including the kick break.
	moveset_def set;
	auto punches = on(0, 0x2003, 5, 59, 69, 70);
	auto kicks = on(0, 0x200c, 5, 1, 9, 10);
	punches.extra = kicks.extra = pair_class;
	set.moves = {{0}, {1, {punches}}, {1, {break_cancel(break_class::one, 5, 1, 9, 10)}},
		{1, {break_cancel(break_class::two, 5, 1, 7, 8)}}, {1, {kicks, automatic(6, 12)}}, {1, {}, true}, {1, {}, true}};
	const world w(set);
	pair_case p;
	p.w = &w;
	p.thrower = {{0, one, 1, 100, 1}, {1, 0, 70, 70, 2}, {2, 0, 10, 10, 3}, {3, 0, 8, 8, 4}};
	p.thrower_words = words_with(210, {{40, one}});
	p.ticks = 180;
	p.lockstep_from = 165;
	const std::array<press, 4> right{{{109, both}, {119, one}, {127, two}, {137, three | four}}};
	for (const bool shared : {false, true})
		for (u32 stage = 0; stage < right.size(); ++stage)
		{
			p.shared = shared;
			std::vector<press> inputs;
			for (u32 earlier = 0; earlier < stage; ++earlier)
				inputs.push_back({right[earlier].at - 2, earlier == 1 ? two : one});
			inputs.push_back(right[stage]);
			p.held_words = words_with(210, inputs, 15, 160, 2);
			std::vector<std::pair<u32, int>> reference;
			check(play_pairs(p, &reference), "the remote break was predicted and corrected");
			check(reference.size() == stage + 2 && reference.back().second == 5, "each stage can break independently");
		}
}

PBD_TEST(PbdThrowBreakPair, BothSeatsKeepASequenceSeparateFromThePunchLatch)
{
	const world w = mount_chain_world();
	pair_case p;
	p.w = &w;
	p.ticks = 120;
	p.lockstep_from = 110;
	p.thrower = {{0, one, 1, 100, 3}};
	p.thrower_words = words_with(150, {{40, one}});
	p.held_words = words_with(150, {{41, one}, {43, one}, {51, two}});
	p.delayed = true;
	play_pairs(p);
	p.delayed = false;
	p.held_words = words_with(150, {{60, one}});
	check(play_pairs(p), "late punches are corrected in the overlapping window");
}

PBD_TEST(PbdThrowBreakPair, BothSeatsKeepTheWholeDirectionalCommandAndLandingAtNormalDelay)
{
	// The last open tick is 48. The same press escapes offline, but its delayed
	// copy arrives after the window on every link, even with only one frame of delay.
	const auto play = [](cancel_def escape, u16 input)
	{
		const world w = single_escape(escape, 28);
		pair_case p;
		p.w = &w;
		p.ticks = 90;
		p.lockstep_from = 80;
		p.thrower = {{0, one, 1, 80, 1}};
		p.thrower_words = words_with(100, {{40, one}});
		p.held_words = words_with(100, {{48, input}});
		p.delayed = true;
		std::vector<std::pair<u32, int>> offline;
		check(!play_pairs(p, &offline), "this command never needs a future word");
		check(offline.size() == 2 && offline.back() == std::pair<u32, int>{49, 2});
	};
	play(on(0x40, 0x2005, 2, 1, 8), forward | one | three);
	play(on(0x40, 0x200a, 2, 1, 8), forward | two | four);
	play(on(0x200, 0x2005, 2, 1, 8), pbd::pad_bits::up | forward | one | three);
	play(on(0x10, 0, 2, 1, 8), pad_back);
	play(on(0x410, 0, 2, 1, 8), pad_back);
	play(on(0, 0x2001, 2, 1, 8), one);
	play(tech_roll(2, 1, 8), four);
}
