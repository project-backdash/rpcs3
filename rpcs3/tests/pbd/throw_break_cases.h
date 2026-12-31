#pragma once

// The holds the throw break tests play: pad words made from presses, the press patterns a sweep tries, and the movesets of each
// kind of throw.
#include "throw_break_model.h"

#include <string>

namespace throw_fixture
{
	struct press
	{
		s64 at = 0;
		u16 buttons = 0;
		u32 frames = 1;
	};

	inline std::vector<u16> timeline(const std::vector<press>& presses, u32 length = 400)
	{
		std::vector<u16> words(length, 0);
		for (const press& p : presses)
			for (s64 b = p.at; b < p.at + static_cast<s64>(p.frames); ++b)
				if (b >= 0 && b < static_cast<s64>(length))
					words[static_cast<std::size_t>(b)] |= p.buttons;
		return words;
	}

	inline scenario online(scenario c, u32 delay, u32 lookahead, hook hooks = hook::rule)
	{
		c.delay = delay;
		c.lookahead = lookahead;
		c.hooks = hooks;
		return c;
	}

	// Keep the original broad sweeps as playback tests of the version that advanced these commands.
	inline scenario version_two(scenario c)
	{
		c.version_two = true;
		return c;
	}

	// The press patterns a sweep tries at boundary k: one press, a short and a long hold, the wrong press first, the wrong
	// press held into the right one, a wrong press held from before the grab plus the right one, the right buttons one
	// at a time a frame apart, and mashing.
	inline std::vector<std::vector<press>> patterns(u16 right, u16 wrong, s64 k, s64 grab)
	{
		std::vector<std::vector<press>> out{
			{{k, right, 1}},
			{{k, right, 3}},
			{{k, right, 40}},
			{{k, wrong, 1}, {k + 2, right, 1}},
			{{k, wrong, 2}, {k + 1, right, 2}},
			{{grab - 8, wrong, 60}, {k, right, 1}},
		};
		const u16 lowest = static_cast<u16>(right & (~right + 1));
		if (right != lowest)
			out.push_back({{k, lowest, 2}, {k + 1, static_cast<u16>(right & ~lowest), 2}});
		std::vector<press> mash;
		for (s64 b = k; b < k + 30; b += 2)
			mash.push_back({b, (b - k) % 4 == 0 ? right : wrong, 1});
		out.push_back(mash);
		return out;
	}

	// How many times each button rises in the words.
	inline std::array<u32, 4> rises(const std::vector<u16>& samples)
	{
		std::array<u32, 4> out{};
		for (std::size_t b = 0; b < samples.size(); ++b)
			for (u32 button = 0; button < 4; ++button)
				out[button] += (samples[b] & button_bits[button]) && !(b && (samples[b - 1] & button_bits[button]));
		return out;
	}

	inline bool fires_at_most_once(const outcome& o, const std::vector<u16>& samples)
	{
		const auto fired = o.fired(), pressed = rises(samples);
		for (u32 button = 0; button < 4; ++button)
			if (fired[button] > pressed[button])
				return false;
		return true;
	}

	// A case and what two runs of it committed, for a failed check.
	inline std::string described(const std::vector<press>& presses, u32 delay, const outcome& got, const outcome& wanted)
	{
		std::string out = " (D " + std::to_string(delay) + ", presses";
		for (const press& p : presses)
			out += " " + std::to_string(p.at) + ":" + std::to_string(p.buttons) + "x" + std::to_string(p.frames);
		for (const outcome* o : {&got, &wanted})
		{
			out += o == &got ? "; ran" : "; wanted";
			for (const auto& [tick, move] : o->commits)
				out += " " + std::to_string(tick) + ":" + std::to_string(move);
		}
		return out + ")";
	}

	struct sweep_counts
	{
		u32 compared = 0, differ_without = 0;
	};

	// Compare every pattern at every boundary with offline timing. Online sweeps delays 0 through 6 and checks that
	// no press fires twice. Practice uses the words before its delay at 3. Without the rule some outcomes change.
	template <typename Patterns>
	sweep_counts sweep(const scenario& base, s64 last, Patterns&& patterns_at, s64 first = -10)
	{
		sweep_counts counts;
		scenario offline = base;
		const s64 grab = base.grab;
		for (s64 k = grab + first; k <= grab + last; ++k)
			for (const auto& presses : patterns_at(k))
			{
				offline.samples = timeline(presses);
				const outcome expected = run(offline);
				check(!expected.refusal && !expected.commits.empty(), "the offline run");
				for (u32 delay = 0; delay <= 6; ++delay)
				{
					const outcome with_rule = run(online(offline, delay, delay));
					check(!with_rule.refusal && !with_rule.slot_changed, "every word the rule reads is at hand; the slot ends as stored");
					check(fires_at_most_once(with_rule, offline.samples), "no press fires twice");
					check(with_rule == expected, "online with the rule runs as offline, on the same ticks" + described(presses, delay, with_rule, expected));
					if (delay == 3)
					{
						scenario practice = online(offline, delay, delay);
						practice.practice = true;
						check(run(practice) == expected, "Practice, from the words before its delay, runs as offline");
					}
					if (delay)
						counts.differ_without += !(run(online(offline, delay, 0)) == expected);
					++counts.compared;
				}
			}
		return counts;
	}

	// A hold with one escape cancel, then an automatic fall into a thrown end: 0 standing (own), 1 the hold, 2 escaped,
	// 3 thrown.
	inline world single_escape(cancel_def escape, u16 thrown_at)
	{
		escape.target = 2;
		moveset_def set;
		set.moves = {{0}, {1, {escape, automatic(3, thrown_at)}}, {1, {}, true}, {1, {}, true}};
		return world(set);
	}

	// Window shapes movesets use, including both windows of a chain throw stage.
	struct window
	{
		u16 first = 0, last = 0, start = 0;
		break_class wanted = break_class::none;
	};

	inline const std::vector<std::vector<window>> shapes{
		{{1, 15, 15, break_class::one}},
		{{1, 15, 1, break_class::two}},
		{{1, 10, 11, break_class::both}},
		{{1, 5, 1, break_class::one}},
		{{10, 23, 24, break_class::two}},
		{{1, 23, 24, break_class::one}},
		{{1, 15, 1, break_class::one}, {91, 99, 100, break_class::one}},
	};

	inline u16 button_for(break_class wanted)
	{
		return wanted == break_class::one ? one : wanted == break_class::two ? two :
		                                                                       both;
	}

	inline u16 wrong_for(break_class wanted)
	{
		return wanted == break_class::one ? two : one;
	}

	// A throw: 0 standing, 1 the hold with its break windows, 2 broken, 3 thrown at frame 200.
	inline world throw_world(const std::vector<window>& windows)
	{
		moveset_def set;
		move_def hold{1};
		for (const window& w : windows)
			hold.cancels.push_back(break_cancel(w.wanted, 2, w.first, w.last, w.start));
		hold.cancels.push_back(automatic(3, 200));
		set.moves = {{0}, hold, {1, {}, true}, {1, {}, true}};
		return world(set);
	}

	inline scenario base_of(const world& w, u32 ticks = 120)
	{
		scenario c;
		c.w = &w;
		c.ticks = ticks;
		return c;
	}

	// A grab's three follow-up holds, escaped with 3 (hold A), 4 (hold B) and 3+4 (hold C). A wrong button restarts the
	// same move at frame 21, past the 1..11 window, so it locks the escape out. 0 standing, 1-3 the holds, 4 escaped,
	// 5 thrown.
	inline world follow_up_holds_world()
	{
		moveset_def set;
		const auto hold = [](u16 right, u16 wrong, int self)
		{
			cancel_def restart = on(0, static_cast<u16>(0x1000 | wrong), self, 1, 11);
			restart.entry = 21;
			return move_def{1, {on(0, right, 4, 1, 11), restart, automatic(5, 40)}};
		};
		set.moves = {{0}, hold(0x4, 0xb, 1), hold(0x8, 0x7, 2), hold(0xc, 0x3, 3), {1, {}, true}, {1, {}, true}};
		return world(set);
	}

	// A tackle: 1 the tackle reads 2 in 1..4 (escape) and 1+2 in 18..19 (reversal); the thrower's
	// follow-ups put the held fighter in 6, a punch that reads nothing, then in 2, the arm lock (by frame `lock_at` of the
	// punch), where 2 four times then 1+2 within 59 frames escapes in 18..65 and six times reverses in 1..60. 0 standing,
	// 3 thrown, 4 escaped, 5 reversed.
	inline world tackle_world(u16 lock_at)
	{
		moveset_def set;
		set.sequences = {{59, {2, 2, 2, 2, 2, 2, 3}}, {59, {2, 2, 2, 2, 3}}};
		set.moves = {
			{0},
			{1, {on(0, 0x2, 4, 1, 4, 10), on(0, 0x3, 5, 18, 19, 20), automatic(6, 22)}},
			{1, {on(0x8007, 0, 5, 1, 60), on(0x8008, 0, 4, 18, 65), automatic(3, 70)}},
			{1, {}, true},
			{1, {}, true},
			{1, {}, true},
			{1, {automatic(2, lock_at)}},
		};
		return world(set);
	}

	// A long mount, whose escapes read input up to frame 250 and which throws at frame 255: back with
	// 1+2 together, or 2 four times then 1+2 within 59 frames, escapes in 30..250. The thrower's punch (move 4) reads
	// nothing and returns to the mount at frame 100. 0 standing, 1 the mount, 2 escaped, 3 thrown.
	inline world mount_world()
	{
		moveset_def set;
		set.sequences = {{59, {2, 2, 2, 2, 3}}};
		cancel_def back_to_mount = automatic(1, 12);
		back_to_mount.entry = 100;
		set.moves = {{0}, {1, {on(0x0010, 0x3, 2, 30, 250), on(0x8007, 0, 2, 30, 250), automatic(3, 255)}}, {1, {}, true}, {1, {}, true},
			{1, {back_to_mount}}};
		return world(set);
	}

	// A lift throw (u/f+1+2): the lift (move 1) breaks on 1+2 in 1..15; the thrower's d/f+2 (here at frame 20 of the lift,
	// or the thrower's own press where a run plays it) puts the held fighter in the follow-up hold (move 3), still in the
	// thrower's moveset, where any held direction in frames 10..28 locks the block out (move 4), back held in 29..30 blocks
	// (move 5), and frame 31 ends in move 4 too. 0 standing, 2 broken.
	inline world lift_world(bool thrower_follows = false)
	{
		moveset_def set;
		move_def lift{1, {break_cancel(break_class::both, 2, 1, 15, 16)}};
		if (!thrower_follows)
			lift.cancels.push_back(automatic(3, 20));
		lift.cancels.push_back(automatic(4, 90));
		set.moves = {{0}, lift, {1, {}, true}, {1, {on(0x03de, 0, 4, 10, 28), on(0x0010, 0, 5, 29, 30), automatic(4, 31)}}, {1, {}, true},
			{1, {}, true}};
		return world(set);
	}

	// A pair's cancel in the thrower's move: class 0x1800, frames first..last, the target committing at `start`.
	inline cancel_def follow_up(u16 first, u16 last, u16 start)
	{
		cancel_def cancel = on(0, 0x2003, -1, first, last, start);
		cancel.extra = 0x1ad6;
		return cancel;
	}

	// A tackle chain: the tackle mounts the held fighter (1), which
	// escapes with 2 in 1..4 and reverses with 1+2 in 18..19; the thrower's mount (9) can start a pair in frames 1..44 that
	// commits at 45: the arm lock (2), where six 2s then 1+2 within 59 frames reverse in 1..60 and four in 18..65 escape; the
	// right punch (3), where 1, 1, 2 within 30 frames escape in 1..20 and 1 breaks in 10..23 (sf 24); or the left-right
	// punch (4), which reads nothing while the thrower's punch (10) can start the arm lock in 1..17. A sequence escape
	// commits on the next tick, so its tick is the one it matched on. 0 standing, 5 escaped, 6 reversed, 7 thrown or up,
	// 8 broken.
	inline world mount_chain_world()
	{
		moveset_def set;
		set.sequences = {{59, {2, 2, 2, 2, 2, 2, 3}}, {59, {2, 2, 2, 2, 3}}, {30, {1, 1, 2}}};
		auto escape = on(0, 0x2002, 5, 1, 4, 10);
		auto reversal = on(0, 0x2003, 6, 18, 19, 20);
		escape.extra = 0x5ad6;
		reversal.extra = pair_class;
		set.moves = {
			{0},
			{1, {escape, reversal, automatic(7, 120)}},
			{1, {on(0x8007, 0, 6, 1, 60), on(0x8008, 0, 5, 18, 65), automatic(7, 95)}},
			{1, {on(0x8009, 0, 5, 1, 20), break_cancel(break_class::one, 8, 10, 23, 24), automatic(7, 44)}},
			{1, {automatic(7, 60)}},
			{1, {}, true},
			{1, {}, true},
			{1, {}, true},
			{1, {}, true},
			{1, {follow_up(1, 44, 45)}},
			{1, {follow_up(1, 17, 18)}},
			{1, {follow_up(1, 121, 122)}},
			{1, {}},
		};
		return world(set);
	}

	// The thrower's pairs from the mount: the arm lock, the right punch, or the left-right punch and then the arm lock.
	enum class mount_path
	{
		lock,
		punch,
		punches_then_lock,
	};

	inline scenario mount_chain(const world& w, mount_path path, u32 ticks = 160)
	{
		scenario c = base_of(w, ticks);
		c.held = 1;
		c.holder = 9;
		if (path == mount_path::lock)
			c.thrower = {{1, 0, 44, 44, 2, 1, 11}};
		else if (path == mount_path::punch)
			c.thrower = {{1, 0, 44, 44, 3, 1, 12}};
		else
			c.thrower = {{1, 0, 44, 44, 4, 1, 10}, {4, 0, 17, 17, 2, 1, 11}};
		return c;
	}
} // namespace throw_fixture
