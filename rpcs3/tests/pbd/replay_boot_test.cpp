#include "pbd_test.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/replay/pbd_replay_boot.h"

#include <cstdint>

using namespace pbd::replay_boot;
using pbd::supported_game::practice_mode;
using pbd::supported_game::versus_mode;
using pbd::test::check;
namespace scene = pbd::supported_game::scene;

PBD_TEST(PbdReplayBoot, AReplayStartsOnlyFromAFreshCharacterSelect)
{
	const observation select{.mode = versus_mode, .scene = scene::character_select, .subscene = scene::nothing_pending, .elapsed_ms = 119999, .readable = true};
	check(ready(select), "Fresh VS select was refused");
	for (const observation state : {
			 observation{.subscene = scene::nothing_pending, .readable = true},
			 observation{.mode = versus_mode, .scene = scene::pre_battle_load, .subscene = scene::nothing_pending, .readable = true},
			 observation{.mode = versus_mode, .scene = scene::character_select, .subscene = 43, .readable = true},
			 observation{.mode = practice_mode, .scene = scene::character_select, .subscene = scene::nothing_pending, .readable = true},
		 })
	{
		check(!ready(state), "Non-VS/select start accepted");
		check(!refusal(state), "An ordinary startup screen was refused instead of waiting");
	}
}

PBD_TEST(PbdReplayBoot, ReachingSelectAtTheDeadlineStillRequiresTheWholeHold)
{
	select_hold hold;
	observation value{.mode = versus_mode, .scene = scene::character_select, .subscene = scene::nothing_pending, .elapsed_ms = 119999, .readable = true};
	for (std::uint32_t i = 1; i <= select_hold_boundaries; ++i, ++value.elapsed_ms)
	{
		check(!refusal(value));
		check(hold.observe(value) == (i == select_hold_boundaries));
	}
	value.subscene = 43;
	check(refusal(value) && !hold.observe(value));
}

PBD_TEST(PbdReplayBoot, AReplayNeedsConsecutiveSelectFramesOfItsOwn)
{
	const observation select{.mode = versus_mode, .scene = scene::character_select, .subscene = scene::nothing_pending, .readable = true};
	select_hold first;
	select_hold second;
	for (std::uint32_t i = 1; i < 120; ++i)
		check(!first.observe(select));
	check(!second.observe(select));
	check(first.observe(select));
	check(!second.observe({.mode = versus_mode, .scene = scene::character_select, .subscene = 43, .readable = true}));
	for (std::uint32_t i = 1; i < 120; ++i)
		check(!second.observe(select));
	check(second.observe(select));
}

PBD_TEST(PbdReplayBoot, APartialReadRestartsTheSelectHold)
{
	observation state{.mode = versus_mode, .scene = scene::character_select, .subscene = scene::nothing_pending, .readable = true};
	select_hold hold;
	for (std::uint32_t i = 1; i < select_hold_boundaries; ++i)
		check(!hold.observe(state));
	state.readable = false;
	check(!refusal(state) && !hold.observe(state) && !hold.boundaries);
	state.readable = true;
	for (std::uint32_t i = 1; i < select_hold_boundaries; ++i)
		check(!hold.observe(state));
	check(hold.observe(state));
}

PBD_TEST(PbdReplayBoot, ARefusedStartSaysWhy)
{
	for (const observation state : {
			 observation{.mode = versus_mode, .scene = scene::round_load, .subscene = scene::nothing_pending, .readable = true},
			 observation{.mode = versus_mode, .scene = scene::round_play, .subscene = scene::nothing_pending, .readable = true},
			 observation{.mode = versus_mode, .scene = scene::character_select, .subscene = 43, .elapsed_ms = 120000, .readable = true},
			 observation{.elapsed_ms = 120000},
		 })
	{
		check(!ready(state), "Unverified/battle/expired start accepted");
		check(refusal(state), "A refused startup has no reason");
	}
}
