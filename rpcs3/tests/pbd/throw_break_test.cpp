// One held fighter on one PC: with the rule every escape lands on the tick it lands on offline, at every input delay.
//
// The fighter is in throw_break_model.h and the holds it is put in are in throw_break_cases.h. The rule's own parts are tested in
// throw_break_rule_test.cpp, two PCs in throw_break_pair_test.cpp, and replays and watchers in throw_break_playback_test.cpp.
#include "throw_break_cases.h"

using namespace throw_fixture;

PBD_TEST(PbdThrowBreak, TheModelBreaksAsTheGameDoesOffline)
{
	// Timed offline: presses up to frame 14 after the grab break, frame 15 misses, and a 1..15 sf 15 break plays 15 frames
	// after the grab whenever the press came.
	const world w = throw_world({{1, 15, 15, break_class::one}});
	scenario c = base_of(w);
	for (s64 k = 0; k <= 14; ++k)
	{
		c.samples = timeline({{c.grab + k, one, 1}});
		check(run(c).committed(2) == c.grab + 15, "frame 0..14 breaks, at frame 15");
	}
	c.samples = timeline({{c.grab + 15, one, 1}});
	check(!run(c).committed(2), "frame 15 misses");
	c.samples = timeline({{c.grab - 1, one, 1}});
	check(!run(c).committed(2), "a press before the grab is forgotten");
	c.samples = timeline({{c.grab, one, 1}});
	check(run(c).committed(2), "a press on the grab frame counts: the hold is committed before the input step");
	c.samples = timeline({{c.grab + 3, two, 1}, {c.grab + 5, one, 1}});
	const outcome first_press = run(c);
	check(!first_press.committed(2) && first_press.wanted == 1 && !first_press.matched, "the first button decides");
	const world press_frame = throw_world({{1, 15, 1, break_class::one}});
	scenario d = base_of(press_frame);
	d.samples = timeline({{d.grab + 6, one, 1}});
	check(run(d).committed(2) == d.grab + 7, "a press-frame break plays on the next tick");
}

PBD_TEST(PbdThrowBreak, AThrowBreakCountsAtOfflineTiming)
{
	u32 compared = 0, differ = 0;
	for (const auto& windows : shapes)
	{
		const world w = throw_world(windows);
		const break_class wanted = windows.front().wanted;
		// Only the old rule fills the gap of a two-window move.
		const auto base = base_of(w, 130);
		const auto counts = sweep(windows.size() > 1 ? version_two(base) : base, windows.back().last + 4, [&](s64 k)
			{
				return patterns(button_for(wanted), wrong_for(wanted), k, 12);
			});
		compared += counts.compared;
		differ += counts.differ_without;
	}
	check(compared > 10000 && differ, "the sweep ran; without the rule late presses miss and early ones count");
}

PBD_TEST(PbdThrowBreakVersionTwo, EveryKindOfEscapeCountsAtOfflineTiming)
{
	struct code
	{
		u16 direction, buttons, right, wrong, first, last;
	};
	const std::vector<code> codes{
		{0, 0x0002, two, one, 1, 2},                                    // 2 fresh: the running tackle's escape
		{0, 0x0003, both, two, 18, 19},                                 // 1+2 fresh on one frame: its reversal
		{0, 0x2003, both, three, 1, 11},                                // one of 1 and 2 fresh with both held
		{0, 0x100f, three, forward, 1, 8},                              // any button fresh
		{0, 0x0004, three, one, 1, 11},                                 // 3 fresh: hold A
		{0, 0x000c, three | four, four, 1, 11},                         // 3+4 fresh: hold C
		{0, 0x4000, two, one, 5, 9},                                    // nothing fresh
		{0, 0x4001, two, one, 5, 9},                                    // nothing held
		{0x0040, 0x2005, forward | one | three, one | three, 1, 10},    // forward held with 1+3, one fresh: a chicken
		{0x0200, 0x200a, up | forward | two | four, two | four, 1, 10}, // up-forward with 2+4: a chicken
		{0x0010, 0x0000, pad_back, forward, 59, 61},                    // back held: an escape by direction
		{0x0410, 0x0000, pad_back, forward, 59, 61},                    // back fresh: the boss fighter's
	};
	u32 differ = 0;
	for (const code& each : codes)
	{
		const world w = single_escape(on(each.direction, each.buttons, 2, each.first, each.last), static_cast<u16>(each.last + 10));
		const auto counts = sweep(version_two(base_of(w, each.last + 40u)), each.last + 4, [&](s64 k)
			{
				return patterns(each.right, each.wrong, k, 12);
			});
		differ += counts.differ_without;
	}
	check(differ, "without the rule the input delay changes escapes");
}

PBD_TEST(PbdThrowBreak, AWrongButtonFirstLocksTheEscapeOutAsOffline)
{
	const world w = follow_up_holds_world();
	const std::array<std::pair<u16, u16>, 3> presses{{{three, one}, {four, three}, {static_cast<u16>(three | four), two}}};
	int move = 1;
	for (const auto& [right, wrong] : presses)
	{
		scenario base = base_of(w, 80);
		base.held = move++;
		sweep(base, 15, [&](s64 k)
			{
				return patterns(right, wrong, k, 12);
			});
		scenario lockout = base;
		lockout.samples = timeline({{lockout.grab + 2, wrong, 1}, {lockout.grab + 4, right, 1}});
		const outcome offline = run(lockout);
		check(offline.last_move() == 5 && !offline.committed(4), "offline: a wrong button first locks the escape out");
		for (u32 delay = 1; delay <= 6; ++delay)
			check(run(online(lockout, delay, delay)) == offline, "online: the same lockout on the same ticks");
	}
}

PBD_TEST(PbdThrowBreakVersionTwo, AMashBegunInTheMountCountsInTheArmLock)
{
	// The mount's own escapes, and its presses mashed into the arm lock that the thrower starts at its frame 45: the mount
	// can still lead into another hold until then, so every press made in it counts at offline timing.
	const world w = mount_chain_world();
	constexpr u32 lock = 44; // the arm lock's first tick after the grab
	for (const auto& buttons : {std::pair<u16, u16>{two, one}, std::pair<u16, u16>{both, two}})
		sweep(version_two(mount_chain(w, mount_path::lock, 140)), 24, [&](s64 k)
			{
				return patterns(buttons.first, buttons.second, k, 12);
			});
	// Mashing from the mount's last frames on into the lock.
	const auto mash = [](s64 k)
	{
		std::vector<std::vector<press>> out;
		for (const u32 count : {3u, 4u, 6u})
			for (const s64 gap : {s64{2}, s64{3}, s64{5}})
			{
				std::vector<press> presses;
				for (u32 n = 0; n < count; ++n)
					presses.push_back({k + gap * n, two, 1});
				presses.push_back({k + gap * count, both, 1});
				out.push_back(presses);
			}
		out.push_back({{k, two, 1}, {k + 2, both, 1}, {k + 4, two, 1}, {k + 6, both, 1}});
		return out;
	};
	const auto counts = sweep(version_two(mount_chain(w, mount_path::lock, 140)), lock + 31, mash, 20);
	check(counts.differ_without, "without the rule the delay moves the mash against the window");
	scenario mashed = version_two(mount_chain(w, mount_path::lock, 140));
	std::vector<press> presses;
	for (const u32 at : {50u, 53u, 56u, 59u})
		presses.push_back({mashed.grab + at, two, 1});
	presses.push_back({mashed.grab + 62, both, 1});
	mashed.samples = timeline(presses);
	check(run(mashed).last_move() == 5, "the model escapes on four presses before 1+2");
	presses.insert(presses.begin(), {{mashed.grab + 44, two, 1}, {mashed.grab + 47, two, 1}});
	mashed.samples = timeline(presses);
	check(run(mashed).last_move() == 6, "and reverses on six");
}

PBD_TEST(PbdThrowBreakVersionTwo, AMashPressBetweenWindowsCountsOnceAtTheDelay)
{
	// A press in a move that reads nothing and that the held fighter's own move led to (here the punch after the tackle;
	// in a moveset, a fighter caught again after an escape), where no hold can go on, keeps the delay: it is never
	// lost, it reaches the command history once, D ticks later, as online without the rule, while the presses inside the lock count at
	// offline timing.
	const world w = tackle_world(4);
	scenario c = version_two(base_of(w, 110));
	const u32 between = c.grab + 22, lock = c.grab + 26;
	const std::vector<press> presses{{between, two, 1}, {c.grab + 44, two, 1}, {c.grab + 47, two, 1}, {c.grab + 50, two, 1}, {c.grab + 53, both, 1}};
	c.samples = timeline(presses);
	const outcome offline = run(c);
	check(offline.last_move() == 4 && offline.committed(4) == c.grab + 54, "offline the punch's press counts: four, then 1+2");
	const auto fresh_ticks = [](const outcome& o, u8 button)
	{
		std::vector<u32> ticks;
		for (u32 at = 0; at < o.history.size(); ++at)
			if (o.history[at].fresh & button)
				ticks.push_back(at);
		return ticks;
	};
	const std::vector<u32> offline_twos = fresh_ticks(offline, 2);
	for (u32 delay = 1; delay <= 6; ++delay)
	{
		const outcome with_rule = run(online(c, delay, delay));
		check(!with_rule.refusal && with_rule.commits == offline.commits, "the escape lands on its offline tick");
		std::vector<u32> twos = fresh_ticks(with_rule, 2);
		check(twos.size() == offline_twos.size(), "every press of 2 counts once");
		check(twos.front() == offline_twos.front() + delay && twos.front() < lock + delay, "the punch's press at the normal delay");
		check(std::equal(twos.begin() + 1, twos.end(), offline_twos.begin() + 1), "the lock's presses at offline timing");
		check(fires_at_most_once(with_rule, c.samples), "none twice");
	}
}

PBD_TEST(PbdThrowBreakVersionTwo, ASequenceSeesPressesInOfflineOrder)
{
	// A sequence matches the command history, so presses made before its move count for it, in order, while they are within
	// its frames. Every press made while the hold can go on (the mount, and the left-right punch that reads nothing, while
	// the thrower can still start a pair) reaches the history at offline timing, so the arm lock's mashes and the right
	// punch's 1, 1, 2 land as offline with presses before and inside them, and the oldest press leaves the sequence's frames
	// on its offline tick.
	const world w = mount_chain_world();
	const auto mash = [](s64 k)
	{
		std::vector<std::vector<press>> out;
		for (const u32 count : {4u, 5u, 6u, 7u})
			for (const s64 gap : {s64{2}, s64{3}, s64{9}})
			{
				std::vector<press> presses;
				for (u32 n = 0; n < count; ++n)
					presses.push_back({k + gap * n, two, 1});
				presses.push_back({k + gap * count, both, 1});
				out.push_back(presses);
			}
		return out;
	};
	u32 differ = 0;
	differ += sweep(version_two(mount_chain(w, mount_path::lock)), 64, mash, 0).differ_without;
	differ += sweep(version_two(mount_chain(w, mount_path::punches_then_lock)), 80, mash, 10).differ_without;
	const auto punch = [](s64 k)
	{
		std::vector<std::vector<press>> out;
		for (const s64 gap : {s64{2}, s64{5}, s64{9}, s64{14}})
		{
			out.push_back({{k, one, 1}, {k + gap, one, 1}, {k + 2 * gap, two, 1}});
			out.push_back({{k, one, 1}, {k + gap, two, 1}, {k + 2 * gap, one, 1}, {k + 3 * gap, two, 1}});
			out.push_back({{k, two, 1}, {k + gap, one, 1}, {k + 2 * gap, one, 1}, {k + 2 * gap + 1, two, 1}});
		}
		return out;
	};
	differ += sweep(version_two(mount_chain(w, mount_path::punch)), 62, punch, 10).differ_without;
	check(differ, "without the rule the delay changes which sequences land");

	// The arm lock opens at grab + 44; six 2s from grab + 30, then 1+2 58 frames after the first reverse, 59 frames after it
	// the first has left the 59 frames and four 2s then 1+2 escape instead.
	for (const s64 after : {s64{58}, s64{59}})
	{
		scenario c = version_two(mount_chain(w, mount_path::lock));
		const s64 first = static_cast<s64>(c.grab) + 30;
		std::vector<press> presses;
		for (s64 n = 0; n < 6; ++n)
			presses.push_back({first + 3 * n, two, 1});
		presses.push_back({first + after, both, 1});
		c.samples = timeline(presses);
		const outcome offline = run(c);
		check(offline.last_move() == (after == 58 ? 6 : 5) && offline.committed(after == 58 ? 6 : 5) == first + after + 1, "offline");
		for (u32 delay = 1; delay <= 6; ++delay)
		{
			const outcome with_rule = run(online(c, delay, delay));
			check(with_rule == offline, "the oldest press ages out on its offline tick" + described(presses, delay, with_rule, offline));
		}
	}
	// A press made before the grab, in the fighter's own moves, keeps the delay. Where its copy arrives in the mount's 2
	// window, too early for it, it never escapes the mount and never reaches the command history either, which offline it
	// does at its tick: a lock whose 59 frames reach back before the grab counts it offline only.
	{
		scenario c = version_two(mount_chain(w, mount_path::lock));
		const s64 grab = static_cast<s64>(c.grab);
		std::vector<press> presses{{grab - 5, two, 1}};
		for (s64 n = 1; n < 6; ++n)
			presses.push_back({grab - 5 + 9 * n, two, 1});
		presses.push_back({grab + 49, both, 1});
		c.samples = timeline(presses);
		const outcome offline = run(c);
		check(offline.last_move() == 6, "offline the press before the grab is the sixth 2: the lock reverses");
		for (u32 delay = 1; delay <= 6; ++delay)
		{
			const outcome with_rule = run(online(c, delay, delay));
			if (delay < 5)
				check(with_rule == offline, "a copy that arrives before the grab reaches the history");
			else
				check(with_rule.committed(1) && !with_rule.committed(5) && !with_rule.committed(6), "one inside the mount's window does neither");
		}
	}
	// The right punch opens at grab + 44: 1 and 1 just before it, then 2 inside, escape at once; 2 before the second 1 does
	// not.
	for (const bool in_order : {true, false})
		for (u32 delay = 1; delay <= 6; ++delay)
		{
			scenario c = version_two(mount_chain(w, mount_path::punch));
			const s64 opens = static_cast<s64>(c.grab) + 44;
			const std::vector<press> presses = in_order ? std::vector<press>{{opens - 3, one, 1}, {opens - 1, one, 1}, {opens + 1, two, 1}} :
			                                              std::vector<press>{{opens - 3, one, 1}, {opens - 1, two, 1}, {opens + 1, one, 1}};
			c.samples = timeline(presses);
			const outcome offline = run(c);
			check(offline.committed(5).has_value() == in_order, "offline");
			const outcome with_rule = run(online(c, delay, delay));
			check(with_rule == offline, "the punch's sequence in offline order" + described(presses, delay, with_rule, offline));
		}
}

PBD_TEST(PbdThrowBreakVersionTwo, AHoldGoesOnOnlyWithTheMoveThatGaveIt)
{
	// The mount outlasts the move whose pair gave it: at grab + 10 the thrower commits a move of its own that can start a
	// pair (a walk, a throw attempt). The hold no longer goes on, so a press between the mount's windows keeps the delay, as
	// online without the rule; while the mount's own move holds the fighter, the same press reaches the command history at offline
	// timing.
	const world w = mount_chain_world();
	const auto fresh_ticks = [](const outcome& o, u8 button)
	{
		std::vector<u32> ticks;
		for (u32 at = 0; at < o.history.size(); ++at)
			if (o.history[at].fresh & button)
				ticks.push_back(at);
		return ticks;
	};
	for (const bool walked : {false, true})
	{
		scenario c = version_two(mount_chain(w, mount_path::lock, 100));
		c.thrower.clear();
		if (walked)
			c.thrower_own = {{c.grab + 10, 11}};
		const u32 at = c.grab + 30;
		c.samples = timeline({{at, one, 1}});
		const outcome offline = run(c);
		check(fresh_ticks(offline, 1) == std::vector<u32>{at}, "offline the press is fresh on its tick");
		for (u32 delay = 1; delay <= 6; ++delay)
		{
			const outcome with_rule = run(online(c, delay, delay));
			const outcome without = run(online(c, delay, delay, hook::none));
			check(!with_rule.refusal && with_rule.commits == offline.commits, "the hold ends as offline");
			check(fresh_ticks(without, 1) == std::vector<u32>{at + delay}, "online today the press is fresh D ticks later");
			check(fresh_ticks(with_rule, 1) == (walked ? fresh_ticks(without, 1) : fresh_ticks(offline, 1)),
				walked ? "a holder that has gone on: the delay" : "the move that gave the mount: offline timing");
		}
	}
}

PBD_TEST(PbdThrowBreakVersionTwo, APressBeforeAHoldThatGoesOnNeverCountsAfterALaterOne)
{
	// 2 just before the grab, 1 just after it. Offline both reach the command history, 2 first. Online the 1 counts at
	// offline timing (the hold can go on), and the 2's copy arrives later: in the mount's 2 window it was too early, and in
	// the gap after it, where the hold goes on, it would reach the history after the 1, so it misses there too. A lock's
	// sequence never reads them out of order.
	const world w = mount_chain_world();
	const auto fresh_ticks = [](const outcome& o, u8 button)
	{
		std::vector<u32> ticks;
		for (u32 at = 0; at < o.history.size(); ++at)
			if (o.history[at].fresh & button)
				ticks.push_back(at);
		return ticks;
	};
	scenario c = version_two(mount_chain(w, mount_path::lock, 100));
	c.samples = timeline({{c.grab - 1, two, 1}, {c.grab + 1, one, 1}});
	const outcome offline = run(c);
	check(fresh_ticks(offline, 2) == std::vector<u32>{c.grab - 1} && fresh_ticks(offline, 1) == std::vector<u32>{c.grab + 1}, "offline");
	for (u32 delay = 1; delay <= 6; ++delay)
	{
		const outcome with_rule = run(online(c, delay, delay));
		check(!with_rule.refusal && with_rule.commits == offline.commits, "the mount as offline");
		check(fresh_ticks(with_rule, 1) == std::vector<u32>{c.grab + 1}, "the 1 at offline timing");
		check(fresh_ticks(with_rule, 2).empty(), "the 2 never after it");
		check(fires_at_most_once(with_rule, c.samples), "nothing twice");
	}
}

PBD_TEST(PbdThrowBreakVersionTwo, ALatePressIsHeldOnlyOnTheStepItFires)
{
	// A hold whose 1, 1, 1, 2 sequence reads presses from frame 10 (its 30 frames reach back from 39), and whose 20..25
	// tell 1+2 (to 2) from a plain 2 (to 3). 1 is held from frame 8, before anything reads it, to frame 19; 2 is pressed at
	// frame 21. Offline 1 is released by then: a plain 2. Online 1's copy fires late, inside the sequence's frames from D 2,
	// and the stock words still hold it at frame 21; held from the word ahead after its step, it is released as offline.
	moveset_def set;
	set.sequences = {{30, {1, 1, 1, 2}}};
	set.moves = {{0}, {1, {on(0x8007, 0, 4, 39, 50), on(0, 0x2003, 2, 20, 25), on(0, 0x2002, 3, 20, 25), automatic(4, 60)}}, {1, {}, true},
		{1, {}, true}, {1, {}, true}};
	const world w(set);
	scenario c = version_two(base_of(w, 100));
	c.samples = timeline({{c.grab + 7, one, 12}, {c.grab + 20, two, 1}});
	const outcome offline = run(c);
	check(offline.last_move() == 3 && offline.committed(3) == c.grab + 21, "offline a plain 2");
	for (u32 delay = 1; delay <= 6; ++delay)
	{
		const outcome with_rule = run(online(c, delay, delay));
		check(with_rule == offline, "a plain 2 at every D" + described({{c.grab + 7, one, 12}, {c.grab + 20, two, 1}}, delay, with_rule, offline));
		check(with_rule.history.size() > c.grab + 7 + delay && with_rule.history[c.grab + 7 + delay].fresh == 1, "the late 1 fires as it arrives");
	}
}

PBD_TEST(PbdThrowBreakVersionTwo, TheExtraEscapesLandOnTheirOfflineTicks)
{
	// Three more inputs take the held fighter out of a hold, so they count as escapes: escape A (back held in 11..40,
	// sf 11), escape B (d/b, d or d/f held in 1..30, sf 41) and escape C (1 in 50..105, sf 96). Each lands on its offline
	// tick at every D.
	struct extra
	{
		cancel_def escape;
		std::vector<std::pair<u16, u16>> presses; // right, wrong
	};
	const std::vector<extra> extras{
		{on(0x0010, 0, 2, 11, 40, 11), {{pad_back, forward}, {static_cast<u16>(pad_back | pad_down), up}}},
		{on(0x000e, 0, 2, 1, 30, 41), {{pad_down, up}, {static_cast<u16>(pad_down | pad_back), forward},
										  {static_cast<u16>(pad_down | forward), pad_back}}},
		{on(0, 0x2001, 2, 50, 105, 96), {{one, two}, {both, three}}},
	};
	u32 differ = 0;
	for (const extra& each : extras)
	{
		const world w = single_escape(each.escape, static_cast<u16>(each.escape.last + 10));
		for (const auto& [right, wrong] : each.presses)
			differ += sweep(version_two(base_of(w, each.escape.last + 40u)), each.escape.last + 4, [&](s64 k)
				{
					return patterns(right, wrong, k, 12);
				}).differ_without;
	}
	check(differ, "without the rule the delay moves them");
}

PBD_TEST(PbdThrowBreak, AGuessedThrowCountsAtOfflineTiming)
{
	// The held fighter guesses 1, 2 or 1+2 in frames 21..45 (a 0x8060 setter keeps it); requirement 208 compares it with
	// the thrower's choice at frame 1 of the guess move. 0 standing, 1 the hold, 2-4 the guesses, 5 thrown, 6 escaped.
	moveset_def set;
	const auto guess = [](u16 buttons, int target, u16 value)
	{
		cancel_def cancel = on(0, buttons, target, 21, 45);
		cancel.requirements = {{0x8060, value}};
		return cancel;
	};
	const auto judged = [](u16 value)
	{
		cancel_def escape = automatic(6, 1);
		escape.requirements = {{208, value}};
		return move_def{1, {escape, automatic(5, 2)}};
	};
	set.moves = {{0}, {1, {guess(0x3, 4, 3), guess(0x1, 2, 1), guess(0x2, 3, 2), automatic(5, 60)}}, judged(1), judged(2), judged(3),
		{1, {}, true}, {1, {}, true}};
	const world w(set);
	for (const u16 choice : {u16{1}, u16{2}, u16{3}})
	{
		scenario base = base_of(w, 100);
		base.attacker_choice = choice;
		sweep(base, 50, [&](s64 k)
			{
				return patterns(choice == 1 ? one : choice == 2 ? two :
																  both,
					choice == 1 ? two : one, k, 12);
			});
	}
}

PBD_TEST(PbdThrowBreak, ATechRollKeepsTheDelay)
{
	// As thrown moves have it: the break window early, any button rolls on landing in frames 60..68 of the same move.
	// 0 standing, 1 the throw (break 1 in 1..10), 2 broken, 3 rolled, 4 down.
	moveset_def set;
	set.moves = {{0}, {1, {break_cancel(break_class::one, 2, 1, 10, 15), tech_roll(3, 60, 68), automatic(4, 80)}}, {1, {}, true},
		{1, {}, true}, {1, {}, true}};
	const world w(set);
	// The break counts ahead.
	sweep(base_of(w, 110), 14, [](s64 k)
		{
			return patterns(one, two, k, 12);
		});
	// A tech roll keeps the delay: at every D, a press lands on the same tick as without the rule.
	u32 compared = 0, as_offline = 0;
	for (s64 k = 12 + 40; k <= 12 + 75; ++k)
		for (const auto& presses : patterns(three, forward, k, 12))
		{
			scenario offline = base_of(w, 110);
			offline.samples = timeline(presses);
			const outcome expected = run(offline);
			for (u32 delay = 1; delay <= 6; ++delay)
			{
				const outcome stock = run(online(offline, delay, 0, hook::none));
				const outcome with_rule = run(online(offline, delay, delay));
				check(!with_rule.refusal && !with_rule.slot_changed && with_rule == stock, "a tech roll on the tick it has without the rule");
				scenario practice = online(offline, delay, delay);
				practice.practice = true;
				check(run(practice) == stock, "in Practice too");
				as_offline += with_rule == expected;
				++compared;
				// A version 2 recording may count landing options as escapes.
				scenario feel = version_two(online(offline, delay, delay));
				feel.tech_rolls = true;
				check(run(feel) == expected, "with the recorded landing rule, at offline timing");
			}
		}
	check(compared > 1000 && as_offline < compared, "the delay still moves tech rolls");
}

PBD_TEST(PbdThrowBreak, TheFirstActionAfterABreakKeepsTheDelay)
{
	// 0 standing; 1 the hold (break 1 in 1..10, sf 11); 2 the break, which reads nothing and returns to the fighter's own
	// moves; 3 recovery, where 1 jabs and 2 kicks; 4 thrown, 5 jabbed, 6 kicked, 7 standing; 8 a thrower's move that can
	// start a pair up to frame 60.
	moveset_def set;
	set.moves = {{0}, {1, {break_cancel(break_class::one, 2, 1, 10, 11), automatic(4, 30)}}, {1, {automatic(3, 4)}},
		{0, {on(0, 0x1, 5, 1, 60), on(0, 0x2, 6, 1, 60), automatic(7, 60)}}, {1, {}, true}, {0, {}, true}, {0, {}, true}, {0, {}, true},
		{1, {follow_up(1, 60, 61)}}};
	const world w(set);
	// The break is a move the fighter queued itself, so nothing after it reads ahead, though the thrower could still start
	// another pair: a press made in the break's animation, which reads nothing, acts in the recovery as online without the rule.
	u32 jabs = 0;
	for (u32 delay = 1; delay <= 6; ++delay)
	{
		scenario c = base_of(w, 120);
		c.holder = 8;
		c.samples = timeline({{c.grab + 1, one, 1}, {c.grab + 13, one, 1}});
		const outcome with_rule = run(online(c, delay, delay)), today = run(online(c, delay, 0, hook::none));
		check(with_rule.commits == today.commits, "the break's animation keeps the delay");
		jabs += with_rule.committed(5).has_value() && !run(c).committed(5);
	}
	check(jabs, "a press there jabs where offline it would not, as online today");
	for (const u16 action : {one, two})
		for (const s64 at : {s64{20}, s64{24}, s64{30}})
		{
			scenario c = base_of(w, 120);
			c.samples = timeline({{c.grab + 4, one, 1}, {c.grab + at, action, 1}});
			const outcome offline = run(c);
			const int acted = action == one ? 5 : 6;
			check(offline.committed(2) && offline.committed(acted), "offline: the break, then the action");
			for (u32 delay = 1; delay <= 6; ++delay)
			{
				const outcome with_rule = run(online(c, delay, delay));
				check(with_rule.committed(2) == offline.committed(2), "the break at offline timing");
				check(with_rule.committed(acted) == *offline.committed(acted) + delay, "the first action after it D ticks later, as online today");
			}
		}
}

PBD_TEST(PbdThrowBreak, ABreakNeverAlsoAttacks)
{
	// 1+2 breaks the throw; in the fighter's own moves after the break, 1+2 is an attack. The break's press is used up, so
	// its copy in the stock words, which arrives in the fighter's own move, never attacks. 0 standing; 1 the hold (1+2 in
	// 1..10, sf 11); 2 the break; 3 recovery; 4 thrown, 5 the 1+2 attack, 6 standing.
	moveset_def set;
	set.moves = {{0}, {1, {break_cancel(break_class::both, 2, 1, 10, 11), automatic(4, 30)}}, {1, {automatic(3, 2)}},
		{0, {on(0, 0x3, 5, 1, 60), automatic(6, 60)}}, {1, {}, true}, {0, {}, true}, {0, {}, true}};
	const world w(set);
	u32 attacks_without_mask = 0;
	for (s64 k = 0; k <= 9; ++k)
		for (const u32 frames : {1u, 3u})
		{
			scenario c = base_of(w, 100);
			c.samples = timeline({{c.grab + k, both, frames}});
			const outcome offline = run(c);
			check(offline.committed(2) && !offline.committed(5), "offline: the break, no attack");
			for (u32 delay = 1; delay <= 6; ++delay)
			{
				const outcome with_rule = run(online(c, delay, delay));
				check(with_rule == offline && !with_rule.committed(5), "the break at offline timing, and no 1+2 attack after it");
				attacks_without_mask += run(online(c, delay, delay, hook::forget_used)).committed(5).has_value();
			}
		}
	check(attacks_without_mask, "a rule that forgot the presses it used would attack with the break's copy");
}

PBD_TEST(PbdThrowBreak, ATooEarlyPressMissesAsOffline)
{
	// A press made up to L ticks before a window opens is too early, as offline, though its copy arrives inside the window.
	// The right button misses; a wrong one decides nothing (no latch, no lockout), so a right press inside the window still
	// escapes. Without the rule the copy counts in the window.
	struct family
	{
		const char* name;
		const world* w;
		int held;
		s64 opens; // the window's first tick after the grab
		u16 right, wrong;
		int escaped;
		u16 all_along = 0; // held through the hold: a chicken's direction
	};
	const world breaks = throw_world({{1, 15, 15, break_class::one}});
	const world late_break = throw_world({{10, 23, 24, break_class::two}});
	const world holds = follow_up_holds_world();
	const world tackle = tackle_world(4);
	const world chicken = single_escape(on(0x0040, 0x2005, 2, 1, 10), 20);
	const world lift = lift_world();
	const std::vector<family> families{
		{"a break", &breaks, 1, 0, one, two, 2},
		{"a break from frame 10", &late_break, 1, 9, two, one, 2},
		{"hold A", &holds, 1, 0, three, one, 4},
		{"hold C", &holds, 3, 0, three | four, two, 4},
		{"the tackle's 2", &tackle, 1, 0, two, one, 4},
		{"the tackle's 1+2", &tackle, 1, 17, both, two, 5},
		{"a chicken", &chicken, 1, 0, one | three, two | four, 2, forward},
		{"the lift", &lift, 1, 0, both, one, 2},
	};
	u32 counted_without = 0, locked_out_without = 0;
	for (const family& each : families)
		for (u32 delay = 1; delay <= 6; ++delay)
			for (s64 before = 1; before <= delay; ++before)
			{
				scenario c = base_of(*each.w, 120);
				c.held = each.held;
				c.version_two = each.w == &chicken;
				const s64 opens = static_cast<s64>(c.grab) + each.opens;
				const std::string where = std::string(" (") + each.name + ", D " + std::to_string(delay) + ", " + std::to_string(before) + " before)";
				c.samples = timeline({{opens - before, each.right, 1}, {0, each.all_along, 200}});
				const outcome early = run(c);
				check(!early.committed(each.escaped), "offline the right press is too early" + where);
				check(run(online(c, delay, delay)) == early, "online with the rule it misses on the same ticks" + where);
				counted_without += run(online(c, delay, 0, hook::none)).committed(each.escaped).has_value();
				c.samples = timeline({{opens - before, each.wrong, 1}, {opens + 1, each.right, 1}, {0, each.all_along, 200}});
				const outcome wrong_first = run(c);
				check(wrong_first.committed(each.escaped).has_value(), "offline the wrong press decides nothing" + where);
				check(run(online(c, delay, delay)) == wrong_first, "online with the rule the right one escapes on the same tick" + where);
				locked_out_without += !run(online(c, delay, 0, hook::none)).committed(each.escaped);
			}
	check(counted_without && locked_out_without, "without the rule an early right press escapes and an early wrong one locks out");
}

PBD_TEST(PbdThrowBreakVersionTwo, BreakWindowsOfOneMoveReadAsOne)
{
	// A chain stage breaks in 1..15 and again in 91..99. Once the first window's check has set the requested break the latch keeps
	// running between them, so offline a press in the gap decides the second window: the right button breaks at its
	// first frame, a wrong one freezes the latch. A gap press counts at offline timing, at every D.
	const world w = throw_world({{1, 15, 1, break_class::one}, {91, 99, 1, break_class::one}});
	u32 differ_without = 0;
	for (u32 delay = 1; delay <= 6; ++delay)
		for (s64 frame = 80; frame <= 90; ++frame)
		{
			scenario c = version_two(base_of(w, 130));
			const s64 at = static_cast<s64>(c.grab) + frame - 1;
			c.samples = timeline({{at, one, 1}});
			const outcome offline = run(c);
			check(offline.committed(2) == c.grab + 91, "offline a gap press breaks at the second window's first frame");
			const outcome with_rule = run(online(c, delay, delay));
			check(with_rule == offline, "online with the rule on the same tick" + described({{at, one, 1}}, delay, with_rule, offline));
			differ_without += !(run(online(c, delay, 0, hook::none)) == offline);
			c.samples = timeline({{at, two, 1}, {c.grab + 90, one, 1}});
			const outcome wrong = run(c);
			check(!wrong.committed(2), "offline a wrong gap press freezes the latch");
			check(run(online(c, delay, delay)) == wrong, "online with the rule too");
		}
	check(differ_without, "without the rule a late gap press breaks late");
}

PBD_TEST(PbdThrowBreak, AButtonHeldIntoAWindowCompletesTheEscapeOnce)
{
	// 1 pressed just before a 1+2 window and held, then 2 inside it: 1+2 breaks, as offline. 1 went fresh before the window
	// offline, so its copy in the stock words, which arrives after 2, never fires: no jab in the fighter's own recovery.
	// 0 standing; 1 the hold (1+2 in 1..10, sf 1); 2 the break; 3 recovery, where 1 jabs; 4 thrown, 5 jabbed, 6 standing.
	moveset_def set;
	set.moves = {{0}, {1, {break_cancel(break_class::both, 2, 1, 10, 1), automatic(4, 30)}}, {1, {automatic(3, 2)}},
		{0, {on(0, 0x1, 5, 1, 60), automatic(6, 60)}}, {1, {}, true}, {0, {}, true}, {0, {}, true}};
	const world w(set);
	u32 cases = 0;
	for (u32 delay = 2; delay <= 6; ++delay)
		for (s64 before = 1; before < delay; ++before)
			for (s64 second = 0; second < static_cast<s64>(delay) - before; ++second)
			{
				scenario c = base_of(w, 100);
				const std::vector<press> presses{{static_cast<s64>(c.grab) - before, one, 12}, {static_cast<s64>(c.grab) + second, two, 2}};
				c.samples = timeline(presses);
				const outcome offline = run(c);
				check(offline.committed(2) && !offline.committed(5), "offline: 1+2 breaks, and the held 1 never jabs");
				const outcome with_rule = run(online(c, delay, delay));
				check(with_rule == offline, "the break on its offline tick" + described(presses, delay, with_rule, offline));
				check(!with_rule.committed(5), "no jab after it" + described(presses, delay, with_rule, offline));
				for (u32 t = static_cast<u32>(c.grab + second) + 1; t < with_rule.history.size(); ++t)
					check(!(with_rule.history[t].fresh & 1), "1 never fresh again after 2 used it");
				++cases;
			}
	check(cases > 30, "the cases ran");
}

PBD_TEST(PbdThrowBreak, AfterAPracticeBlankHeldButtonsAreFreshAgain)
{
	// Practice blanks a step's word under its input display controls, and the step after it sees every held
	// button fresh again, offline and online alike. The rule leaves previous_held as the game left it there, before the grab as in a hold.
	const world w = throw_world({{1, 15, 15, break_class::one}});
	for (const u32 blank : {6u, 16u})
		for (u32 delay = 1; delay <= 6; ++delay)
		{
			scenario c = base_of(w);
			c.practice = true;
			c.blanked = {blank};
			c.samples = timeline({{0, one | three, 40}});
			const outcome today = run(online(c, delay, 0, hook::none)), with_rule = run(online(c, delay, delay));
			check(!with_rule.refusal && with_rule == today && with_rule.history == today.history,
				"every held button fresh again after the blank, as today (blank at " + std::to_string(blank) + ", D " + std::to_string(delay) + ")");
		}
}

PBD_TEST(PbdThrowBreak, DirectionsAndOtherButtonsKeepTheDelay)
{
	// Inside a break window only 1 and 2 move: the stick and buttons 3 and 4 reach the command history as online without the rule, and
	// the slot holds the stock word after every step.
	const world w = throw_world({{1, 15, 15, break_class::one}, {91, 99, 100, break_class::one}});
	scenario c = base_of(w, 130);
	std::vector<press> presses{{c.grab + 6, one, 1}, {c.grab - 3, three, 2}, {c.grab + 4, four, 3}, {c.grab + 9, three | four, 2}};
	c.samples = timeline(presses);
	for (u32 b = 0; b < c.samples.size(); ++b)
		if (b % 7 < 3)
			c.samples[b] = static_cast<u16>(c.samples[b] | ((b / 7) % 2 ? pad_back : up | forward));
	for (u32 delay = 1; delay <= 6; ++delay)
	{
		const outcome with_rule = run(online(c, delay, delay)), stock = run(online(c, delay, 0, hook::none));
		check(!with_rule.slot_changed && with_rule.committed(2) == run(c).committed(2), "the break at offline timing; the slot as stored");
		check(with_rule.history.size() == stock.history.size() || with_rule.commits != stock.commits, "the same steps");
		const std::size_t steps = std::min(with_rule.history.size(), stock.history.size());
		for (std::size_t at = 0; at < steps; ++at)
		{
			const step_fields &ruled = with_rule.history[at], &plain = stock.history[at];
			check(ruled.direction == plain.direction && ruled.changed == plain.changed, "the stick as online today");
			check((ruled.fresh & 0xc) == (plain.fresh & 0xc) && (ruled.held & 0xc) == (plain.held & 0xc), "buttons 3 and 4 as online today");
		}
	}
}

PBD_TEST(PbdThrowBreakVersionTwo, TheLiftsJustFrameBlockLandsOnItsOfflineTick)
{
	// The lift throw (u/f+1+2): after the thrower's d/f+2 the held fighter, still in the thrower's moveset, blocks the punch
	// by holding back in frames 29..30 of the follow-up hold, and locks the block out by holding any direction in 10..28.
	// The scan reads the directions of the word ahead there, so the block lands on its offline tick at every D.
	const world w = lift_world();
	scenario base = version_two(base_of(w, 100));
	const auto stick = [&](s64 k)
	{
		std::vector<std::vector<press>> out;
		for (const u16 way : {pad_back, static_cast<u16>(pad_back | pad_down), forward})
			for (const u32 frames : {1u, 2u, 4u, 30u})
				out.push_back({{k, way, frames}});
		out.push_back({{k, pad_back, 2}, {k + 3, both, 1}});
		return out;
	};
	const auto counts = sweep(base, 60, stick);
	check(counts.differ_without, "without the rule the delay moves the block");
	// Frame 1 of the follow-up hold: the lift's frame 20 queues it, the next tick commits it.
	scenario c = base;
	const s64 entered = c.grab + 20;
	c.samples = timeline({{entered + 28, pad_back, 2}});
	const outcome offline = run(c);
	check(offline.last_move() == 5, "offline: back at frame 29 blocks");
	c.samples = timeline({{entered + 27, pad_back, 3}});
	check(run(c).last_move() == 4, "back from frame 28 locks the block out");
	c.samples = timeline({{entered + 28, pad_back, 2}});
	u32 late = 0;
	for (u32 delay = 1; delay <= 6; ++delay)
	{
		check(run(online(c, delay, delay)) == offline, "the block on its offline tick");
		late += !(run(online(c, delay, delay, hook::without_view)) == offline);
	}
	check(late, "a scan that saw the stock directions would miss it");
}

PBD_TEST(PbdThrowBreak, AFightersOwnMovesKeepTheDelay)
{
	// The fighter's own move with a button cancel: the rule never moves an input and writes nothing.
	moveset_def own_set;
	own_set.moves = {{0, {on(0, 0x1, 1, 1, 100)}}, {0, {}, true}};
	const world own(own_set);
	scenario standing = base_of(own);
	standing.grab = 1000;
	standing.snapshots = true;
	standing.samples = timeline({{30, one, 1}});
	for (u32 delay = 1; delay <= 6; ++delay)
	{
		const outcome stock = run(online(standing, delay, 0, hook::none));
		const outcome with_rule = run(online(standing, delay, delay));
		check(stock.snapshots == with_rule.snapshots && stock.committed(1) == with_rule.committed(1), "the fighter's own moves keep the delay");
	}
}

namespace
{
	// A mirror match: both fighters run from one loaded moveset. 0 standing, 1 the hold (break 1 in 1..10; 2 in 18..19), 2 broken,
	// 3 escaped, 4 thrown.
	world mirror_world()
	{
		moveset_def mirror_set;
		mirror_set.moves = {{0}, {1, {break_cancel(break_class::one, 2, 1, 10, 11), on(0, 0x2, 3, 18, 19), automatic(4, 40)}}, {1, {}, true},
			{1, {}, true}, {1, {}, true}};
		return world(mirror_set);
	}
} // namespace

PBD_TEST(PbdThrowBreak, ABreakInASharedMovesetKeepsItsOfflineTiming)
{
	// The paired class identifies the hold even when the two players share the same bank.
	const world mirror = mirror_world();
	scenario shared = base_of(mirror);
	shared.shared = true;
	for (const s64 k : {s64{14}, s64{17}, s64{21}})
	{
		shared.samples = timeline({{k, one, 1}});
		check(run(online(shared, 3, 3)) == run(shared), "a break in a shared moveset at offline timing");
	}
	shared.samples = timeline({{shared.grab + 17, two, 1}});
	check(run(online(shared, 3, 3)) == run(shared), "a direct button escape in a shared bank");
	check(run(version_two(online(shared, 3, 3))) == run(online(shared, 3, 0, hook::none)), "version 2 ignores shared-bank commands");
}

PBD_TEST(PbdThrowBreak, AComputerFighterPlaysAsStock)
{
	// It never reaches the word load.
	const world mirror = mirror_world();
	scenario computer = base_of(mirror);
	computer.computer = true;
	computer.samples = timeline({{computer.grab + 3, one, 1}});
	check(run(online(computer, 3, 3)) == run(online(computer, 3, 0, hook::none)), "computer fighters play as stock");
}

PBD_TEST(PbdThrowBreak, TheRuleOffOrADelayOfZeroWritesNothing)
{
	// Rule off and L = 0 leave every byte as the game left it: the slot, previous_held and everything the step builds.
	const world w = throw_world({{1, 15, 15, break_class::one}});
	scenario c = base_of(w);
	c.snapshots = true;
	for (const s64 k : {s64{10}, s64{14}, s64{20}, s64{26}})
	{
		c.samples = timeline({{k, one, 1}, {k + 3, two, 4}});
		for (u32 delay = 0; delay <= 6; ++delay)
			check(run(online(c, delay, 0)).snapshots == run(online(c, delay, 0, hook::none)).snapshots, "L = 0 writes nothing");
	}
	// With L, the slot ends each tick as the input update left it.
	c.samples = timeline({{14, one, 1}});
	const outcome ran = run(online(c, 3, 3));
	check(!ran.refusal && ran.committed(2) && !ran.slot_changed, "the slot is the stock word after every step");
}

PBD_TEST(PbdThrowBreak, ABreakCountsAtOfflineTimingAroundGameEvents)
{
	// A paused simulation, a KO inside the window and frames without fresh presses happen to the game state, so they fall
	// on the same ticks offline and online. A press made only while the simulation is paused is one no step sees offline;
	// online its stock copy arrives after the pause, and since the word ahead never showed it, it misses in the window as
	// offline (without the rule it breaks there).
	const world w = throw_world({{1, 15, 15, break_class::one}});
	u32 hidden = 0;
	for (u32 delay = 1; delay <= 6; ++delay)
		for (s64 k = 12; k <= 32; ++k)
		{
			scenario offline = base_of(w);
			const std::vector<press> presses{{k, one, 2}};
			offline.samples = timeline(presses);
			for (const auto& events : {std::vector<u32>{16, 17}, std::vector<u32>{13}, std::vector<u32>{22, 23, 24}})
				for (const int kind : {0, 1, 2})
				{
					scenario c = offline;
					(kind == 0 ? c.paused : kind == 1 ? c.closed_gate :
														c.no_fresh) = events;
					const outcome with_rule = run(online(c, delay, delay)), expected = run(c);
					const std::string where =
						described(presses, delay, with_rule, expected) + " event " + std::to_string(kind) + " at " + std::to_string(events.front());
					check(!with_rule.refusal, "no refusal" + where);
					hidden += kind == 0 && listed(events, static_cast<u32>(k)) && listed(events, static_cast<u32>(k + 1)) &&
					          !(run(online(c, delay, 0, hook::none)) == expected);
					check(with_rule == expected, "events change both timelines alike" + where);
					// A held button is fresh again after a closed gate, offline as online.
					check(kind == 1 || fires_at_most_once(with_rule, c.samples), "no press fires twice" + where);
				}
		}
	check(hidden, "presses made only in a pause, which count without the rule");
}

PBD_TEST(PbdThrowBreak, APauseLongerThanTheKeptRowsLosesNoBreak)
{
	// Practice keeps 2048 rows and its menu pauses the simulation, so the first step after a long pause inside a hold
	// compares with a step whose row is gone. The record carries what that step left.
	const world w = throw_world({{1, 15, 15, break_class::one}});
	scenario offline = base_of(w, 3300);
	for (u32 t = 17; t < 3017; ++t)
		offline.paused.push_back(t);
	for (const s64 k : {s64{14}, s64{16}, s64{3017}, s64{3019}, s64{3026}, s64{3027}})
	{
		offline.samples = timeline({{k, one, 1}}, 3300);
		scenario practice = online(offline, 3, 3);
		practice.practice = true;
		const outcome result = run(practice);
		check(!result.refusal, "no refusal after a pause longer than the rows Practice keeps");
		check(result == run(offline), "breaks as offline across the pause");
	}
	// Button 1 held from before the grab and through the pause is not fresh after it.
	offline.samples = timeline({{7, one, 3030}}, 3300);
	scenario practice = online(offline, 3, 3);
	practice.practice = true;
	check(!run(offline).committed(2) && run(practice) == run(offline), "a button held through the pause");
}

PBD_TEST(PbdThrowBreak, AStepTheRuleDoesNotModelEndsTheMatch)
{
	// Where the step ran from something the rule does not model, the rule ends the session rather than leave the game on
	// a word it would not have read.
	const world w = throw_world({{1, 15, 15, break_class::one}});
	scenario base = base_of(w);
	const auto refusal = [](const scenario& c)
	{
		return run(online(c, 3, 3)).refusal;
	};
	// Button 1 pressed at frame 3: the step that fires it holds a word other than the stock one.
	base.samples = timeline({{14, one, 1}});
	check(!refusal(base), "the modelled game");
	scenario blanked = base;
	blanked.blanked = {14};
	check(says(refusal(blanked), "throw_break_model_mismatch"), "a step word blanked outside Practice");
	blanked.practice = true;
	check(!run(online(blanked, 3, 3)).refusal && run(online(blanked, 3, 3)) == run(blanked), "Practice's blank, as offline");
	// The modelled events keep passing the check: the plan reads previous_held as the game left it, also after input mode 0.
	scenario events = base;
	events.paused = {13};
	events.closed_gate = {15};
	events.no_fresh = {16};
	events.edge_reset = {18};
	check(!refusal(events), "a paused simulation, a closed gate, a no-fresh frame and input mode 0 are modelled");
}

PBD_TEST(PbdThrowBreak, TheFirstPunchDecidesEvenWhenTheSecondIsOneFrameLater)
{
	const world w = throw_world({{1, 15, 15, break_class::both}});
	for (const u16 first : {one, two})
		for (const u32 separation : {0u, 1u, 2u, 3u})
			for (const bool before : {false, true})
			{
				scenario c = base_of(w, 40);
				const u32 second = c.grab + (before ? 0 : separation);
				c.samples = timeline({{second - separation, first, 8}, {second, static_cast<u16>(both ^ first), 8}});
				const bool breaks = !separation || before;
				const outcome offline = run(c);
				check(offline.committed(2).has_value() == breaks, "offline latch at the first scan");
				for (u32 delay = 1; delay <= max_lookahead; ++delay)
				{
					const outcome played = run(online(c, delay, delay));
					check(played == offline, "both button orders agree with the zero-delay latch");
					check(!played.rows[second + 1][0].use.reads(), "no second look once the latch is set");
				}
			}
}

PBD_TEST(PbdThrowBreak, MissingTheCommandBeforeItsWindowCannotCostTheLastEscape)
{
	auto escape = on(0, 0x2003, 2, 3, 11, 12);
	escape.extra = pair_class;
	const world w = single_escape(escape, 14);
	auto c = base_of(w, 36);
	c.actor = side_1;
	c.port = 1;
	c.snapshots = true;
	c.samples = timeline({{c.grab + 10, both, 1}});
	const auto clean = run(online(c, 2, 2));
	const auto recovered = run(online(c, 2, 2, hook::miss_command));
	check(!clean.refusal && clean.last_move() == 2 && clean == recovered);
	check(clean.snapshots == recovered.snapshots && !recovered.slot_changed);
	check(!recovered.rows[c.grab][1].held_move && clean.rows[c.grab][1].held_move);
}

PBD_TEST(PbdThrowBreak, OnlyTheFirstPressInEachButtonWindowCounts)
{
	// A latch distinguishes the first punch. A direct command would normally try again every frame.
	for (const auto& [code, right, wrong] : std::array<std::array<u16, 3>, 6>{{{0x2001, one, two}, {0x2002, two, one}, {0x2003, both, one},
			 {0x2004, three, one}, {0x2008, four, two}, {0x200c, three | four, three}}})
	{
		auto escape = on(0, code, 2, 3, 11, 12);
		escape.extra = pair_class;
		const world w = single_escape(escape, 14);
		for (const bool shared : {false, true})
			for (u32 delay = 1; delay <= max_lookahead; ++delay)
			{
				scenario c = base_of(w, 36);
				c.shared = shared;
				const u32 first = c.grab + 2, last = c.grab + 10;
				const auto check_press = [&](std::vector<press> presses, bool success)
				{
					c.samples = timeline(presses);
					const outcome result = run(online(c, delay, delay));
					if (result.refusal || result.last_move() != (success ? 2 : 3))
						check(false, "one choice per stage" + described(presses, delay, result, run(c)));
					check(fires_at_most_once(result, c.samples));
					for (u32 i = 0; i < result.rows.size(); ++i)
					{
						const port_record& r = result.rows[i][0];
						check(!r.view && !(r.use.mask & ~escape_buttons));
						if (i < first || i > last)
							check(!r.use.reads());
					}
				};
				check_press({{last, right}}, true);
				check_press({{first, wrong}}, false);
				check_press({{first, wrong}, {first + 2, right}}, false);
				check_press({{first - 1, right}}, false);
				check_press({{last + 1, right}}, false);
				check_press({{c.grab - 1, right, 20}}, false);
				check_press({{first - 1, wrong}, {last, right}}, true);
				check_press({{first, right, 20}}, true);
				if (code == 0x2003 || code == 0x200c)
					check_press({{first, wrong, 4}, {first + 1, static_cast<u16>(right ^ wrong)}}, false);
			}
	}
}

PBD_TEST(PbdThrowBreak, AClosedWindowNeverBorrowsAButton)
{
	const world tiger = throw_world({{1, 15, 1, break_class::one}, {91, 99, 100, break_class::one}});
	const world tackle = mount_chain_world();
	for (u32 delay = 1; delay <= max_lookahead; ++delay)
	{
		scenario c = base_of(tiger, 118);
		c.samples = timeline({{c.grab + 98, one}});
		const auto played = run(online(c, delay, delay));
		check(played == run(c) && played.committed(2));
		for (u32 age = 16; age <= 90; ++age)
			check(!played.rows[c.grab + age - 1][0].use.reads(), "the gap between the two checks is closed");
		c = mount_chain(tackle, mount_path::lock);
		c.samples = timeline({{c.grab, one}, {c.grab + 18, both}});
		const auto reversed = run(online(c, delay, delay));
		check(reversed.committed(6) == c.grab + 20, "the reversal is a separate opportunity");
		for (u32 age = 5; age < 18; ++age)
			check(!reversed.rows[c.grab + age - 1][0].use.reads(), "no look-ahead to feed a later sequence");
	}
}

PBD_TEST(PbdThrowBreak, WholeCommandsAndLandingKeepTheirDelay)
{
	const world mix = mount_world(), chain = mount_chain_world(), lift = lift_world();
	const auto compare = [](scenario c, const std::vector<press>& inputs)
	{
		c.samples = timeline(inputs);
		c.snapshots = true;
		for (u32 delay = 1; delay <= max_lookahead; ++delay)
		{
			const auto stock = run(online(c, delay, 0, hook::none)), result = run(online(c, delay, delay));
			check(result == stock && result.history == stock.history && result.snapshots == stock.snapshots, "one delayed command" + described(inputs, delay, result, stock));
			for (const auto& row : result.rows)
				check(!row[0].use.reads() && !row[0].view && !row[0].writes);
		}
	};
	for (const auto& cancel : {on(0x40, 0x2005, 2, 1, 10), on(0x200, 0x200a, 2, 1, 10), on(0x10, 0, 2, 1, 10),
			 on(0x410, 0, 2, 1, 10), on(0xe, 0, 2, 1, 10), on(0x8001, 0, 2, 1, 10), tech_roll(2, 1, 10),
			 on(0, 0x4000, 2, 1, 10), on(0, 0x4001, 2, 1, 10)})
	{
		const world w = single_escape(cancel, 20);
		auto c = base_of(w, 40);
		for (const bool tech : {false, true})
		{
			c.tech_rolls = tech;
			for (const u16 way : numpad_table[0])
				compare(c, {{10, way, 3}, {12, one | three}, {14, two | four}, {16, way, 4}, {21, both}, {22, three}});
		}
	}
	auto c = base_of(lift, 60);
	c.held = 3;
	for (const u16 way : numpad_table[0])
		compare(c, {{c.grab + 28, way, 2}});
	c = base_of(chain);
	c.held = 2;
	compare(c, {{13, two}, {16, two}, {19, two}, {22, two}, {25, two}, {28, two}, {31, both}});
	compare(base_of(mix, 280), {{41, pad_back | both}, {60, two}, {64, two}, {68, two}, {72, two}, {78, both}});
}

PBD_TEST(PbdThrowBreak, AUsedButtonCannotJoinAnAttackAfterRelease)
{
	moveset_def set;
	set.moves = {{0}, {1, {break_cancel(break_class::one, 2, 1, 10, 1)}},
		{0, {on(0, 0x2003, 3, 1, 30), on(0, 0x2002, 4, 1, 30)}}, {0, {}, true}, {0, {}, true}};
	const world w(set);
	for (u32 delay = 1; delay <= max_lookahead; ++delay)
	{
		scenario c = base_of(w, 40);
		c.samples = timeline({{c.grab, one, 15}, {c.grab + 1, two}});
		const auto result = run(online(c, delay, delay));
		check(result.committed(4) == c.grab + delay + 2 && !result.committed(3), "only the independent 2 may attack");
		check(result.fired()[0] == 1);
	}
}

PBD_TEST(PbdThrowBreak, ASequenceCannotBorrowTheBreaksTiming)
{
	const world w = mount_chain_world();
	for (u32 delay = 1; delay <= max_lookahead; ++delay)
	{
		auto c = base_of(w, 72);
		c.held = 3;
		// The sequence finishes in the 10..23 latch window. Its last 2 must arrive at the normal delay.
		c.samples = timeline({{12, one}, {14, one}, {22, two}});
		const auto result = run(online(c, delay, delay));
		check(result.committed(5) == 23 + delay && result.history == run(online(c, delay, 0, hook::none)).history);
		c.samples = timeline({{c.grab + 22, one}});
		check(run(online(c, delay, delay)).committed(8) == c.grab + 24, "a separate one-press break still works");
	}
}

PBD_TEST(PbdThrowBreak, LinkedEscapesDoNotLendTheirTimingToGuardOrRecovery)
{
	// An end link can lead to a timed any-button escape or a mount guard. Only the
	// former releases the fighter. The same commands on a free fighter stay delayed.
	moveset_def set;
	set.moves = {{0}, {1, {automatic(2, 3)}}, {1, {on(0, 0x100f, 3, 43, 47, 47)}}, {1, {}, true},
		{1, {automatic(5, 3)}}, {1, {on(0, 0x2003, 6, 1, 255), on(0, 0x2001, 6, 1, 255), on(0, 0x2002, 6, 1, 255)}}, {1, {}, true}};
	const world w(set);
	for (const bool shared : {false, true})
		for (u32 delay = 1; delay <= max_lookahead; ++delay)
		{
			auto c = base_of(w, 80);
			c.shared = shared;
			for (const auto key : button_bits)
			{
				c.samples = timeline({{c.grab + 49, key}});
				const auto escaped = run(online(c, delay, delay));
				check(escaped.committed(3) == c.grab + 50 && escaped.rows[c.grab + 49][0].use.mask == escape_buttons);
			}
			c.held = 4;
			for (const u16 key : {one, two, both})
			{
				c.samples = timeline({{c.grab + 10, key}});
				const auto guard = run(online(c, delay, delay));
				check(guard.committed(6) == c.grab + 11 + delay && !guard.rows[c.grab + 10][0].use.reads());
			}
		}
}

PBD_TEST(PbdThrowBreak, AChainCanMoveFromAPunchBreakToAKickBreak)
{
	// The leg lock has a 1+2 break, followed by a separate pair with a one-frame 3+4.
	// A bomb gives 3+4 until 15 and still takes a losing 1 or 2 until 20.
	auto kick = on(0, 0x200c, 4, 54, 54, 55);
	kick.extra = pair_class;
	auto bomb = on(0, 0x200c, 4, 1, 15, 20);
	bomb.extra = pair_class;
	moveset_def set;
	set.moves = {{0}, {1, {break_cancel(break_class::both, 4, 1, 15, 1)}}, {1, {kick}},
		{1, {on(0, 0x1003, 5, 2, 20, 20), bomb}}, {1, {}, true}, {1, {}, true}};
	const world w(set);
	for (u32 delay = 1; delay <= max_lookahead; ++delay)
	{
		auto c = base_of(w, 100);
		c.thrower = {{1, 0, 16, 16, 2}};
		const u32 at = c.grab + 16 + 53;
		for (const int offset : {-1, 0, 1})
		{
			c.samples = timeline({{c.grab, one}, {static_cast<s64>(at) + offset, three | four}});
			const auto result = run(online(c, delay, delay));
			check(result.committed(4).has_value() == (offset == 0), "the one-frame stage");
			check(!result.rows[at - 1][0].use.reads() && !result.rows[at + 1][0].use.reads());
		}
		c.held = 3;
		c.samples = timeline({{c.grab + 14, three | four}});
		check(run(online(c, delay, delay)).committed(4) == c.grab + 20);
		c.samples = timeline({{c.grab + 1, one}, {c.grab + 2, three | four}});
		check(run(online(c, delay, delay)).committed(5) == c.grab + 20);
		c.samples = timeline({{c.grab + 15, two}});
		const auto closed = run(online(c, delay, delay));
		check(!closed.rows[c.grab + 15][0].use.reads() && closed == run(online(c, delay, 0, hook::none)));
	}
}

PBD_TEST(PbdThrowBreak, ASeparateBreakBesideADirectionNeverChangesTheStick)
{
	moveset_def set;
	set.moves = {{0}, {1, {break_cancel(break_class::both, 2, 1, 15, 1), on(0xe, 0, 3, 1, 30, 41)}}, {1, {}, true}, {1, {}, true}};
	const world w(set);
	for (u32 delay = 1; delay <= max_lookahead; ++delay)
		for (const u16 way : numpad_table[0])
		{
			auto c = base_of(w, 60);
			c.samples = timeline({{c.grab + 14, static_cast<u16>(way | both)}});
			const auto result = run(online(c, delay, delay));
			const auto& row = result.rows[c.grab + 14][0];
			check(result.committed(2) == c.grab + 15 && row.use.mask == both && !row.view);
			check(result.history[c.grab + 14].direction == 0x20, "only the break reaches this scan");
			c.samples = timeline({{c.grab + 20, way}});
			const auto later = run(online(c, delay, delay));
			check(!later.rows[c.grab + 20][0].use.reads() && later == run(online(c, delay, 0, hook::none)));
		}
}

PBD_TEST(PbdThrowBreak, AnUnsuccessfulTackleChoiceKeepsItsPlaceInALaterMash)
{
	const world w = mount_chain_world();
	auto c = mount_chain(w, mount_path::lock);
	for (u32 delay = 1; delay <= max_lookahead; ++delay)
		for (const u32 first : {16u, 17u, 18u, 19u})
		{
			const u32 at = c.grab + first;
			// 2 alone cannot reverse the tackle. It can be the oldest of four
			// presses at the inclusive history limit in the following arm lock.
			c.samples = timeline({{at, two}, {at + 20, two}, {at + 30, two}, {at + 40, two}, {at + 58, both}});
			const auto stock = run(online(c, delay, 0, hook::none)), result = run(online(c, delay, delay));
			check(stock.committed(5) == at + 59 + delay);
			check(result == stock && result.history == stock.history, "a failed reversal cannot age out a later mash");
		}
}

PBD_TEST(PbdThrowBreak, AQueuedBreakDoesNotTakeTheNextAttack)
{
	// A successful 1 queues the escape for frame 4. The scan cannot run again
	// before the commit. A separate 2 pressed on frame 4 must keep its delay.
	auto escape = on(0, 0x2001, 2, 1, 10, 4);
	escape.extra = pair_class;
	moveset_def set;
	set.moves = {{0}, {1, {escape}}, {0, {on(0, 0x2003, 3, 1, 30), on(0, 0x2002, 4, 1, 30)}}, {0, {}, true}, {0, {}, true}};
	const world w(set);
	for (u32 delay = 1; delay <= max_lookahead; ++delay)
	{
		auto c = base_of(w, 40);
		c.samples = timeline({{c.grab, one, 20}, {c.grab + 3, two}});
		const auto played = run(online(c, delay, delay));
		check(played.committed(2) == c.grab + 4 && !played.committed(3));
		check(played.committed(4) == c.grab + 4 + delay);
		for (u32 age = 1; age <= 3; ++age)
			check(!played.rows[c.grab + age][0].use.reads(), "a queued break needs no more input");
	}
}
