#pragma once

// Recorded sets of the throw break tests, and their playback as a replay or a watched game runs them.
#include "throw_break_link.h"

#include <initializer_list>

namespace throw_fixture
{
	// A replay or a watched game of a set, as the native playback runs it (begin_throw_break_tick, then the input probes): each tick
	// takes the setting its recording names there (take_recorded) and reads the recorded words ahead. `words` are the words
	// each tick ran, both ports, as a game file's input rows and a watcher's frames hold them; `at_hand(t)` is how many of them
	// the player holds when tick t runs. Playback starts at tick `first` from `from` with nothing carried, as a round jump
	// does, or at 0 from the game's start; `keep_at` keeps the state before that tick.
	struct playback
	{
		const char* refusal = nullptr;
		std::vector<u64> digests;
		std::vector<std::array<port_record, 2>> rows;
		std::vector<std::vector<u8>> proofs;
		std::vector<std::pair<u32, int>> commits;
		std::optional<fighter> kept;
	};

	// A continuing watcher reaches the next battle from a select tick with no input step.
	struct watch_start
	{
		u32 tick = 0;
		std::array<port_record, 2> before{};
	};

	template <typename AtHand>
	playback play_back(const scenario& c, const std::vector<std::array<u16, 2>>& words, const lookahead_rounds& rounds, AtHand&& at_hand,
		const fighter* from = nullptr, u32 first = 0, u32 keep_at = ~0u, bool capture_proofs = false, const watch_start* watch = nullptr)
	{
		playback out;
		session_state state;
		state.configure_playback(rounds.any());
		fighter f = from ? *from : start(c);
		span_cache spans;
		out.rows.resize(words.size());
		out.digests.resize(words.size());
		for (u32 t = first; t < words.size(); ++t)
		{
			if (t == keep_at)
				out.kept = f;
			auto& row = out.rows[t];
			const auto* before = t > first ? &out.rows[t - 1] : watch ? &watch->before :
			                                                            nullptr;
			// Rebase step indices to the current game after carrying the last select row.
			const u32 index = !t && watch ? watch->tick : t;
			for (u32 port = 0; port < 2; ++port)
				carry(row[port], before ? &(*before)[port] : nullptr, index, history_start(true, true, index, 0));
			const lookahead_setting value = rounds.at(t);
			if ((out.refusal = take_recorded(row, before, value, true)))
				break;
			const auto held_at = [&](u16 port, u32 source) -> std::optional<u16>
			{
				if (source >= at_hand(t) || source >= words.size())
					return std::nullopt;
				return held_mask(words[source][port]);
			};
			scenario run = c;
			run.hooks = state.on ? hook::rule : hook::none;
			run.tech_rolls = value.tech_rolls;
			tick(run, f, spans, row, t, words[t][c.port], state.lookahead_of(row), held_at, words[t][1 - c.port]);
			out.digests[t] = f.digest();
			if (capture_proofs)
				out.proofs.push_back(f.proof_bytes());
			if ((out.refusal = f.refusal))
				break;
		}
		out.commits = f.commits;
		return out;
	}

	// What a watcher holds when it runs each tick. The frames sent before it joined come at once, in packets of `packet`;
	// after that one packet arrives every `every` ticks of play. It runs a tick only once it holds the frames through
	// t + `ahead`, or the game's last frame (local_channel::reserve with lookahead_frames).
	inline std::vector<u32> watcher_frames(u32 total, u32 joined, u32 packet, u32 every, u32 ahead)
	{
		std::vector<u32> held(total);
		u32 received = std::min(total, (joined + packet - 1) / packet * packet), clock = 0;
		for (u32 t = 0; t < total; ++t)
		{
			while (!(received > t + ahead || received == total))
				if (++clock % every == 0)
					received = std::min(total, received + packet);
			held[t] = received;
		}
		return held;
	}

	// The set each playback test plays: the tackle with the thrower's arm lock and a mash begun in the punch, held on either
	// side, and the other worlds the two-PC tests play.
	struct recorded_set
	{
		pair_setup setup;
		pair_result played;
	};

	inline recorded_set record_set(const pair_case& p, u16 side, u32 delay, u32 link = 1)
	{
		recorded_set out;
		scenario c = base_of(*p.w, p.ticks);
		c.grab = ~0u;
		c.thrower = p.thrower;
		c.hooks = hook::rule;
		c.port = side;
		c.actor = side ? side_1 : side_0;
		pair_setup& s = out.setup;
		s.c = c;
		s.delay = delay;
		s.samples[side] = p.held_words;
		s.samples[1 - side].assign(p.thrower_words.size(), 0);
		for (std::size_t b = 0; b + delay < p.thrower_words.size(); ++b)
			s.samples[1 - side][b] = p.thrower_words[b + delay];
		s.link = links[link];
		s.max_prediction = link >= 2 ? 8 : 5;
		s.lockstep_from = p.lockstep_from;
		s.seed = (u64{side} << 40) ^ (u64{delay} << 32) ^ (u64{link} << 24) ^ p.ticks ^ 77;
		out.played = play_pair(s);
		check(!out.played.fault, out.played.fault ? out.played.fault : "");
		return out;
	}

	inline pair_case tackle_case(const world& w)
	{
		pair_case p;
		p.w = &w;
		p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}, {6, held_mask(two), 1, 25, 2, 1}};
		p.ticks = 200;
		p.lockstep_from = 180;
		p.thrower_words = words_with(240, {{40, one | three, 1}, {70, two, 1}}, 5, 200, 7);
		p.held_words = words_with(240, {{66, two, 1}, {69, two, 1}, {85, two, 1}, {88, two, 1}, {91, both, 1}}, 30, 120, 4);
		return p;
	}

	inline pair_case break_case(const world& w)
	{
		pair_case p;
		p.w = &w;
		p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
		p.ticks = 280;
		p.lockstep_from = 260;
		p.thrower_words = words_with(320, {{40, one | three, 1}}, 5, 300, 6);
		p.held_words = words_with(320, {{55, one, 1}}, 30, 70, 3);
		return p;
	}

	inline pair_case mount_case(const world& w)
	{
		pair_case p;
		p.w = &w;
		p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}, {1, held_mask(one), 20, 90, 4, 1}};
		p.ticks = 300;
		p.lockstep_from = 285;
		p.thrower_words = words_with(340, {{40, one | three, 1}, {71, one, 1}}, 5, 320, 9);
		p.held_words = words_with(340, {{150, two, 1}, {153, two, 1}, {156, two, 1}, {159, two, 1}, {162, both, 1}}, 30, 300, 4);
		return p;
	}

	inline lookahead_rounds rounds_of(std::initializer_list<std::pair<u32, u32>> changes)
	{
		lookahead_rounds rounds;
		for (const auto& [from, ahead] : changes)
			check(rounds.add(from, {{ahead, ahead}}), "a round's setting in input order");
		return rounds;
	}

	inline const auto everything = [](u32)
	{
		return ~0u;
	};

	// A hold that ends in the fighter's own moveset, so the steps after it keep its last word: the CatchUpAfterAHold moves,
	// with the grab from the thrower's 1+3 on tick 40 and the held player's 2 at frame 4 of the hold.
	inline world jump_world()
	{
		moveset_def set;
		set.moves = {{0}, {1, {on(0, 0x2, 2, 1, 10), automatic(4, 30)}}, {1, {automatic(3, 2)}}, {0, {on(0, 0x2, 5, 1, 60), automatic(6, 60)}},
			{1, {}, true}, {0, {}, true}, {0, {}, true}};
		return world(set);
	}

	inline pair_case jump_case(const world& w)
	{
		pair_case p;
		p.w = &w;
		p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
		p.ticks = 160;
		p.lockstep_from = 150;
		p.thrower_words = words_with(200, {{40, one | three, 1}}, 5, 160, 6);
		p.held_words = words_with(200, {{45, two, 1}}, 30, 140, 3);
		return p;
	}

	// The lift with the thrower's d/f+2 on tick 60 and the held player's back at frames 29..30 of the follow-up hold.
	inline pair_case lift_case(const world& w)
	{
		pair_case p;
		p.w = &w;
		p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}, {1, held_mask(two), 15, 65, 3, 1}};
		p.ticks = 160;
		p.lockstep_from = 140;
		p.thrower_words = words_with(200, {{40, one | three, 1}, {60, two, 1}}, 5, 160, 5);
		p.held_words = words_with(200, {{90, pad_back, 2}});
		return p;
	}

	// The last tick whose step read ahead, for the held fighter's port.
	inline u32 last_read_ahead(const std::vector<std::array<port_record, 2>>& rows, u16 port)
	{
		u32 last = 0;
		for (u32 t = 0; t < rows.size(); ++t)
			if (rows[t][port].use.reads())
				last = t;
		check(last, "the hold read ahead");
		return last;
	}
} // namespace throw_fixture
