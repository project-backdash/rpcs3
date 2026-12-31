// The result screen of a round whose copying fighter's next style is still loading: two PCs whose loads finish at
// different boundaries must take the same press.
#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_exit_gate_rule.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

using pbd::test::check;

namespace
{
	namespace rule = pbd::exit_gate_rule;
	using u32 = rule::u32;
	using u8 = std::uint8_t;

	constexpr u32 lag = 8, segment = 3, never = ~0u;

	// One PC as the session drives the rule at its boundaries: watch, then open once both ready indices are `lag` old.
	struct pc
	{
		u32 loaded_at = 0, ready = 0, through = 0, left_at = 0;
		u32 appears = 0;                 // the first fresh boundary that shows the screen
		std::array<u32, 2> hidden{0, 0}; // fresh boundaries from [0] to before [1] do not show it
		bool opened = false, waiting = false;
		rule::round_exit round{};
		rule::ready_ring peer_ready{};
		std::vector<u8> held = std::vector<u8>(1000);

		bool boundary(u32 b)
		{
			const bool shown = b >= appears && (b < hidden[0] || b >= hidden[1]);
			const auto seen = !shown ? rule::screen::other : b >= loaded_at ? rule::screen::loaded :
			                                                                  rule::screen::loading;
			const bool gated = round.watch(b, segment, seen, ready, opened, waiting);
			through = b;
			bool hold = gated && !opened;
			const u32 r = rule::ready_for(peer_ready, segment, round.from());
			if (hold && rule::due(ready, b, lag) && rule::due(r, b, lag))
			{
				opened = true;
				round.open(b);
				hold = false;
			}
			held[b] = hold;
			return hold;
		}
		// The other PC's announcement, `delay` boundaries after it was made.
		void receive(const std::vector<u32>& sent, u32 b, u32 delay)
		{
			if (b >= delay && sent[b - delay])
				rule::keep_ready(peer_ready, segment, sent[b - delay]);
		}
	};

	struct match
	{
		std::array<pc, 2> pcs;
		std::array<std::vector<u32>, 2> sent{std::vector<u32>(1000), std::vector<u32>(1000)};

		// Runs boundaries [from, to). START is pressed on the boundaries of `presses`; a PC leaves the screen on a press
		// that finds its style loaded and the screen not held.
		void run(u32 from, u32 to, const std::vector<u32>& presses, bool both_hold = true)
		{
			if (both_hold)
				for (auto& one : pcs)
					one.round.peer_holds(segment);
			for (u32 b = from; b < to; ++b)
				for (u32 i = 0; i < 2; ++i)
				{
					auto& one = pcs[i];
					if (one.left_at)
						continue;
					one.receive(sent[1 - i], b, 2);
					const bool hold = one.boundary(b);
					sent[i][b] = one.ready;
					for (const u32 press : presses)
						if (press == b && !hold && b >= one.loaded_at && b >= one.appears && (b < one.hidden[0] || b >= one.hidden[1]))
							one.left_at = b;
				}
		}
	};

	std::vector<u32> every(u32 from, u32 to, u32 step)
	{
		std::vector<u32> out;
		for (u32 b = from; b < to; b += step)
			out.push_back(b);
		return out;
	}
} // namespace

PBD_TEST(PbdExitGateRule, BothPcsTakeTheSamePressWhicheverLoadsFirst)
{
	for (const u32 first : {0u, 1u})
	{
		// A press on every boundary finds the earliest one either PC accepts.
		match game;
		game.pcs[first].loaded_at = 110;
		game.pcs[1 - first].loaded_at = 130;
		game.run(100, 300, every(100, 300, 1));
		check(game.pcs[0].left_at && game.pcs[0].left_at == game.pcs[1].left_at, "The two PCs must leave the result screen on one boundary");
		check(game.pcs[0].left_at == 130 + lag);
	}
	// A press between the two loads is lost on both.
	match game;
	game.pcs[0].loaded_at = 110;
	game.pcs[1].loaded_at = 130;
	game.run(100, 300, {120, 200});
	check(game.pcs[0].left_at == 200 && game.pcs[1].left_at == 200);
}

PBD_TEST(PbdExitGateRule, AReplayedBoundaryGetsTheAnswerItFirstHad)
{
	match game;
	game.pcs[0].loaded_at = 110;
	game.pcs[1].loaded_at = 130;
	game.run(100, 200, {});
	for (auto& one : game.pcs)
	{
		// Boundaries before the screen, across its opening and after it.
		for (u32 b = 90; b < 200; ++b)
			check(one.round.held(b, segment, b >= 100 ? rule::screen::loaded : rule::screen::other) == (one.held[b] != 0), "A rollback must see the hold the boundary ran with");
		check(one.held[100] && one.held[137] && !one.held[138]);
	}
}

// The press that brings up the screen reaches the other PC late: that one first sees it some boundaries on, after running
// the ticks before again.
PBD_TEST(PbdExitGateRule, AScreenSeenLaterOnOnePcOpensOnOneBoundary)
{
	for (const u32 late : {0u, 1u})
		for (const u32 loaded : {90u, 102u, 130u})
		{
			match game;
			for (auto& one : game.pcs)
				one.loaded_at = loaded;
			auto& behind = game.pcs[late];
			behind.appears = 104;
			game.run(100, 300, every(100, 300, 1));
			check(game.pcs[0].left_at && game.pcs[0].left_at == game.pcs[1].left_at);
			for (u32 b = 100; b < 104; ++b)
				check(behind.round.held(b, segment, rule::screen::loaded), "A tick run again on the new screen must not leave it");
		}
}

// A wrong prediction shows the screen, the correction takes it back, and it comes for good a little later.
PBD_TEST(PbdExitGateRule, AScreenTakenBackKeepsWhatWasAnnouncedForIt)
{
	match game;
	for (auto& one : game.pcs)
		one.loaded_at = 90;
	game.pcs[0].hidden = {102, 105};
	game.pcs[1].appears = 105;
	game.run(100, 300, every(100, 300, 1));
	check(game.pcs[0].left_at && game.pcs[0].left_at == game.pcs[1].left_at);
}

PBD_TEST(PbdExitGateRule, EveryRoundAgreesAfresh)
{
	match game;
	game.pcs[0].loaded_at = 110;
	game.pcs[1].loaded_at = 130;
	game.run(100, 150, {});
	// The next round: the screen is not shown in between, and the other PC is the slower one.
	for (u32 i = 0; i < 2; ++i)
		game.pcs[i].round.watch(150, segment, rule::screen::other, game.pcs[i].ready, game.pcs[i].opened, game.pcs[i].waiting);
	game.pcs[0].loaded_at = 460;
	game.pcs[1].loaded_at = 410;
	game.run(400, 600, every(400, 600, 1));
	check(game.pcs[0].left_at == 460 + lag && game.pcs[1].left_at == 460 + lag, "The round before must not open this one");
}

PBD_TEST(PbdExitGateRule, APeerThatNeverBecomesReadyKeepsTheScreenWithoutStoppingTheGame)
{
	match game;
	game.pcs[0].loaded_at = 110;
	game.pcs[1].loaded_at = never;
	game.run(100, 900, every(100, 900, 7));
	check(!game.pcs[0].left_at && !game.pcs[1].left_at && game.pcs[0].held[899]);
	// The ready PC knows the other was not ready `lag` earlier, so its boundaries run on: only the screen waits.
	check(rule::decided(0, game.pcs[1].through, 899 - 2, lag));
}

PBD_TEST(PbdExitGateRule, APeerThatHoldsNoResultScreensChangesNothing)
{
	// An earlier version announces no battle gate: the screen is never held, and each PC takes a press as before.
	match game;
	game.pcs[0].loaded_at = 110;
	game.pcs[1].loaded_at = 130;
	game.run(100, 300, {120, 200}, false);
	check(game.pcs[0].left_at == 120 && game.pcs[1].left_at == 200);
	for (const auto& one : game.pcs)
		check(!one.round.held(115, segment, rule::screen::loaded) && !one.ready);

	// Nor does a gate announced for an earlier segment.
	rule::round_exit round;
	round.peer_holds(segment - 1);
	u32 ready = 0;
	bool opened = false, waiting = false;
	check(!round.watch(100, segment, rule::screen::loading, ready, opened, waiting));
}

PBD_TEST(PbdExitGateRule, LaterReadyIndicesReplaceEarlierOnesAndStaleOnesAreIgnored)
{
	rule::ready_ring ring{};
	rule::keep_ready(ring, segment, 40);
	rule::keep_ready(ring, segment, 40 + rule::one_screen); // the same screen
	check(rule::ready_for(ring, segment, 0) == 40);
	rule::keep_ready(ring, segment, 400);
	rule::keep_ready(ring, segment, 40); // a delayed message of the round before
	check(rule::ready_for(ring, segment, 0) == 400 && rule::ready_for(ring, segment, 399) == 400);
	check(!rule::ready_for(ring, segment, 400) && !rule::ready_for(ring, segment + 1, 0));
}

PBD_TEST(PbdExitGateRule, ReadsTheCopyingFightersStyleAsTheExitTestDoes)
{
	namespace game_address = pbd::game_address;
	std::map<u32, u8> memory;
	const auto put = [&](u32 address, u32 value, u32 size)
	{
		for (u32 i = 0; i < size; ++i)
			memory[address + i] = static_cast<u8>(value >> 8 * (size - 1 - i));
	};
	const auto read = [&](u32 address, void* data, u32 size)
	{
		auto* out = static_cast<u8*>(data);
		for (u32 i = 0; i < size; ++i)
		{
			const auto byte = memory.find(address + i);
			if (byte == memory.end())
				return false;
			out[i] = byte->second;
		}
		return true;
	};
	put(game_address::pending_phase, 12, 4);
	for (u32 actor = 0; actor < 2; ++actor)
	{
		put(game_address::actor(actor) + pbd::actor_field::fighter, 1, 2);
		put(game_address::actor(actor) + pbd::actor_field::side, actor, 2);
	}
	check(rule::look(read) == rule::screen::other, "No copying fighter: nothing to wait for");

	put(game_address::actor(1) + pbd::actor_field::fighter, game_address::mokujin, 2);
	const std::array<u32, 2> entries{0x20000, 0x30000};
	for (u32 method = 0; method < 2; ++method)
	{
		const u32 groups = method ? game_address::readiness_groups_alternate : game_address::readiness_groups;
		put(groups + 4, 2, 4); // side 1, group 2
		const u32 handle = game_address::resource_handles + 8 * (6 * 2 + 3 + method);
		put(handle, entries[method], 4);
		put(handle + 4, 77, 4);
		for (u32 word = 0; word < 0x50; word += 4) // the reader takes the entry's head in one piece
			put(entries[method] + word, 0, 4);
		put(entries[method] + 0xc, 77, 4);
		put(entries[method] + 0x48, 7, 4);
	}
	check(rule::look(read) == rule::screen::loaded);
	const auto missing = [&](u32 absent)
	{
		return rule::look([&](u32 address, void* data, u32 size)
			{
				return address != absent && read(address, data, size);
			});
	};
	check(missing(game_address::pending_phase) == rule::screen::other);
	check(missing(game_address::actor(1) + pbd::actor_field::fighter) == rule::screen::other);
	check(missing(game_address::actor(1) + pbd::actor_field::side) == rule::screen::loading);
	check(missing(entries[0]) == rule::screen::loading);
	for (const u32 entry : entries)
	{
		put(entry + 0x48, 4, 4);
		check(rule::look(read) == rule::screen::loading);
		put(entry + 0x48, 7, 4);
	}
	put(game_address::pending_phase, 11, 4);
	check(rule::look(read) == rule::screen::other);
}
