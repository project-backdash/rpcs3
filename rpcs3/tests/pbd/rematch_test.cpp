#include "pbd_test.h"

#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/core/match/pbd_rematch.h"
#include "Emu/PBD/emulator/match/pbd_rematch_native.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"

using pbd::test::check;

using namespace pbd::rematch;

PBD_TEST(PbdRematch, ALoadingScreenCanRunForTheWholePeerWait)
{
	// The gate can hold the screen while both games keep running neutral ticks at 60 Hz.
	for (const u32 first : {0u, 5700u})
	{
		for (const bool repick : {false, true})
		{
			const u32 select = repick ? 99 * 60 : 0;
			const auto ready = first + select + 120 * 60;
			load_gates gates;
			const auto within = [&](u32 at)
			{
				return within_load_limit(first, at, repick, gates.observe(at, pbd::supported_game::scene::pre_vs_load, !repick));
			};
			check(within(first + select));
			check(within(ready), "the load ran out of boundaries before the peer wait ended");
			check(within(ready + 8), "the gate still has to run its lag");
			const auto last = ready + 4096 + (repick ? 2048 : 0);
			check(within(last));
			check(!within(last + 1), "a load that never reaches battle is still bounded");
			check(within_load_limit(first, last + 1, repick, gates.observe(last + 1, pbd::supported_game::scene::round_load, !repick), true),
				"the last tick reached battle and its picks still need checking");
		}
		check(!within_load_limit(first, first + 4097, false, 0), "the stock request has not begun");
	}
	check(!within_load_limit(5700, 5699, false, 0));
	check(!within_load_limit(5700, 5699, false, 0, true));
	check(!within_load_limit(~u32{0} - 100, 100, true, 0));
}

PBD_TEST(PbdRematch, BothLoadsAroundTheVSScreenCanWaitInOneGame)
{
	constexpr u32 first = 5700, wait = 120 * 60;
	load_gates gates;
	using namespace pbd::supported_game::scene;
	check(gates.observe(first, mode_init, true) == 0);
	check(gates.observe(first + 90, pre_vs_load, true) == 90);
	check(gates.observe(first + 90 + wait, pre_battle_load, true) == 90 + wait);
	const auto ready = first + 90 + 2 * wait;
	const auto loading = gates.observe(ready, round_load, true);
	check(within_load_limit(first, ready, false, loading), "a second slow screen exhausted the first screen's allowance");
	check(!within_load_limit(first, ready + 4097, false, gates.observe(ready + 4097, round_load, true)));
	gates = {};
	check(gates.observe(first, mode_init, false) == 0 && gates.observe(first + wait, character_select, false) == 0);
}

PBD_TEST(PbdRematch, TheNextSetsLoadFollowsTheSealedGame)
{
	sealed_state previous{1, 5700, 0, {{12, 32}, 17}, {3, 2, {100, 100}}};
	for (u32 game = 0; game < 32; ++game)
	{
		load next{.previous_game = 1,
			.next_game = 1,
			.end_frame = previous.end_frame,
			.epoch = previous.epoch + 1,
			.selected = {{12, 32}, game % 2 ? 17u : 20u},
			.rules = previous.rules,
			.random_stage = true};
		check(validate(next, previous, false, true) == error::none);
		check(validate(next, previous, false) == error::stale_game);
		native_load loader;
		check(loader.arm(next, previous, false, 1, game + 1, true) && loader.straight_to_vs());
		auto stale = next;
		++stale.epoch;
		check(validate(stale, previous, false, true) == error::stale_epoch);
		stale = next;
		++stale.end_frame;
		check(validate(stale, previous, false, true) == error::changed_end);
		previous = {1, previous.end_frame + 100, next.epoch, next.selected, next.rules};
	}
}

PBD_TEST(PbdRematch, OnlyPicksTheGameCanLoadStartAFixedSet)
{
	const selection selected{{12, 32}, 17};
	const options rules{3, 2, {100, 100}};
	constexpr u64 generation = 0x71a11;
	pbd::character_rule::configure(generation, true);
	for (unsigned variant = 0; variant < 10; ++variant)
	{
		native_load start;
		auto picks = selected;
		auto settings = rules;
		if (variant == 0)
			picks.rows[0] = 85;
		if (variant == 1)
			picks.rows[1] = 85;
		if (variant == 2)
			picks.stage = 35;
		if (variant == 3)
			settings.rounds = 2;
		if (variant == 4)
			settings.time_index = 5;
		if (variant == 5)
			settings.handicap[1] = 90;
		if (variant == 8)
			picks.rows[0] = 81;
		if (variant == 9)
			picks.rows[1] = 84;
		check(!start.arm_start(picks, settings, variant == 6 ? 0 : generation, variant == 7 ? 1 : 0));
		check(!start.active());
	}
	native_load start;
	check(start.arm_start(selected, rules, generation, 0) && start.straight_to_vs());
	check(!start.arm_start(selected, rules, generation, 0));
	for (const u32 stage : {0u, 13u, 15u, 34u, 37u})
	{
		native_load other;
		check(other.arm_start({{12, 32}, stage}, rules, generation, 0), "an original stage or the boss stage starts a game");
	}
	for (const u32 stage : {14u, 16u, 35u, 36u, 38u})
	{
		native_load other;
		check(!other.arm_start({{12, 32}, stage}, rules, generation, 0), "an id with no stage behind it is refused");
	}
	pbd::character_rule::configure(0, false);
}

namespace
{
	// The first game as it ended, and the load of a Rematch that changes nothing.
	const sealed_state previous{1, 5700, 0, {{12, 32}, 17}, {3, 2, {100, 100}}};
	const load same{.previous_game = 1, .next_game = 2, .end_frame = 5700, .epoch = 1, .selected = previous.selected, .rules = previous.rules};
} // namespace

PBD_TEST(PbdRematch, ACharacterChangeFreesOnlyTheChoosersRow)
{
	// Change character: the loser's side picks again. The load still freezes both previous rows and the stage.
	for (u32 side = 0; side < 2; ++side)
	{
		auto repick = same;
		repick.repick = side;
		check(valid(repick) && validate(repick, previous, false) == error::none);
		// Only a decided game has a loser, and the stage stays, so neither a draw nor a random stage combines with it.
		auto replayed = repick;
		replayed.next_game = 1;
		check(validate(replayed, previous, true) == error::repick_after_draw);
		auto random = repick;
		random.random_stage = true;
		random.selected.stage = 31;
		check(!valid(random) && validate(random, previous, false) == error::invalid_load);
		// The frozen rows still describe the last game: a load that names another row for either side is stale.
		for (u32 port = 0; port < 2; ++port)
		{
			auto changed = repick;
			++changed.selected.rows[port];
			check(validate(changed, previous, false) == error::changed_fighters);
		}
		// What the next game applied: any row for the chooser, the frozen row for the other side and the frozen stage.
		const u32 kept = side ^ 1u;
		selection applied = repick.selected;
		applied.rows[side] = 77;
		check(matches(repick, applied) && !matches(same, applied));
		applied.rows[kept] = 77;
		check(!matches(repick, applied));
		applied = repick.selected;
		applied.stage = 31;
		check(!matches(repick, applied));
		check(matches(repick, repick.selected) && matches(same, same.selected));
	}
	auto outside = same;
	outside.repick = 2;
	check(!valid(outside) && validate(outside, previous, false) == error::invalid_load);
}

PBD_TEST(PbdRematch, OnlyAValidLoadThatIsReadyHoldsThePeer)
{
	for (bool ready : {false, true})
		for (bool held : {false, true})
		{
			const auto peer = gate_resource(true, false, true, ready, held);
			check(peer.announce == ready && peer.hold == (ready && held));
			const auto stale = gate_resource(true, true, false, ready, held);
			check(!stale.announce && !stale.hold);
			const auto stock = gate_resource(false, false, true, ready, held);
			check(!stock.announce && !stock.hold);
			check(gate_resource(false, true, true, ready, held).hold);
		}
}

PBD_TEST(PbdRematch, OnlyARandomStageMayDifferFromTheLastGame)
{
	check(validate(same, previous, false) == error::none);
	auto changed = same;
	changed.selected.stage = 31;
	changed.random_stage = true;
	check(validate(changed, previous, false) == error::none);
	changed.random_stage = false;
	check(validate(changed, previous, false) == error::changed_stage);
	changed = same;
	changed.random_stage = true;
	check(validate(changed, previous, false) == error::changed_stage);
}

PBD_TEST(PbdRematch, ALoadThatDiffersFromTheLastGameIsRefused)
{
	auto changed = same;
	for (unsigned port = 0; port < 2; ++port)
	{
		changed = same;
		++changed.selected.rows[port];
		check(validate(changed, previous, false) == error::changed_fighters);
		changed = same;
		--changed.rules.handicap[port];
		check(validate(changed, previous, false) == error::invalid_load);
	}
	changed = same;
	changed.rules.time_index = 3;
	check(validate(changed, previous, false) == error::changed_options);
	changed = same;
	++changed.end_frame;
	check(validate(changed, previous, false) == error::changed_end);
	changed = same;
	++changed.previous_game;
	check(validate(changed, previous, false) == error::stale_game);
	changed = same;
	++changed.next_game;
	check(validate(changed, previous, false) == error::stale_game);
	changed = same;
	changed.epoch = 2;
	check(validate(changed, previous, false) == error::stale_epoch);
	changed = same;
	changed.epoch = 0;
	check(validate(changed, previous, false) == error::invalid_load);
	changed = same;
	changed.selected.rows[0] = 85;
	check(validate(changed, previous, false) == error::invalid_load);
	changed = same;
	changed.selected.stage = 38;
	check(validate(changed, previous, false) == error::invalid_load);
}

PBD_TEST(PbdRematch, ADrawIsReplayedOnItsOwnStageInTheNextEpoch)
{
	auto changed = same;
	changed.next_game = 1;
	check(validate(changed, previous, true) == error::none);
	changed.random_stage = true;
	changed.selected.stage = 31;
	check(validate(changed, previous, true) == error::changed_stage);
	auto drawn = previous;
	drawn.epoch = 1;
	changed = same;
	changed.next_game = 1;
	changed.epoch = 2;
	check(validate(changed, drawn, true) == error::none);
	changed.epoch = 1;
	check(validate(changed, drawn, true) == error::stale_epoch);
}

PBD_TEST(PbdRematch, ASetWhoseEpochsRanOutIsRefused)
{
	// Force the serial limit directly. Wrapping it could treat an old rematch as the next game.
	auto exhausted = previous;
	exhausted.epoch = max_serial;
	check(validate(same, exhausted, false) == error::invalid_state);
}

PBD_TEST(PbdRematch, OnlyARepickCanKeepTheListedBossStage)
{
	const selection played{{81, 32}, 0x25};
	check(loaded_selection(played, 1, {{81, 12}, 0x23}));
	check(!loaded_selection(played, 1, {{81, 12}, 17}));
	check(!loaded_selection(played, 1, {{32, 12}, 0x23}));
	check(!loaded_selection(played, {}, {{81, 32}, 0x23}));
}
