#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_move_catalog.h"
#include "Emu/PBD/core/practice/pbd_practice_reference.h"

#include <cstdint>
#include <map>

using pbd::test::check;

PBD_TEST(PbdPracticeReference, AdvantageComparesTheReactionWithTheRecovery)
{
	using namespace pbd::practice::reference;
	const terminal block{19, 255, 0x8001, true}, jab_hit{25, 255, 0x8001, true}, df1_hit{30, 255, 0x8001, true};
	const auto jab = calculate({10, 10, 39, true, true, {26, 255, 0x8001, true}}, block, jab_hit);
	check(jab.startup == 10u && jab.active == 1u && jab.recovery == 16u && jab.block_stun == 19u && jab.hit_stun == 25u && jab.on_block == 3 && jab.on_hit == 9,
		"jab reference comes from the attack's terminal and separate standing reactions");
	const auto df1 = calculate({13, 14, 48, true, true, {34, 255, 0x8001, true}}, block, df1_hit);
	check(df1.active == 2u && df1.recovery == 20u && df1.on_block == -2 && df1.on_hit == 9,
		"recovery follows the final active frame while advantage assumes first-active contact");
	const auto hop = calculate({15, 17, 51, true, true, {46, 255, 0x8001, true}}, block, {64, 255, 0x8004, true});
	check(hop.on_block == -12 && !hop.on_hit && !hop.hit_stun, "a floor terminal never masquerades as standing hit advantage");
	check(!calculate({10, 10, 39, true, true, {39, 255, 0x8001, true}}, {}, {}).on_block,
		"a missing block reaction is unavailable even when attacker recovery is known");
	check(!calculate({10, 10, 39, true, false, {26, 255, 0x8001, true}}, block, jab_hit).recovery,
		"a timing script cannot be flattened into a static reference");
	check(!calculate({10, 11, 39, true, true, {9, 255, 0x8001, true}}, block, jab_hit).recovery,
		"an endpoint before the active window is not recovery");
	check(!calculate({0, 0, 39, true, true, {26, 255, 0x8001, true}}, block, jab_hit).startup,
		"malformed attack timing cannot establish any calculated frame data");
	const auto even = calculate({10, 10, 39, true, true, {26, 255, 0x8001, true}}, {16, 255, 0x8001, true});
	check(even.on_block == 0, "a calculated even advantage is a number, not unavailable");
}

PBD_TEST(PbdPracticeReference, AMovesTimingComesFromItsOwnTables)
{
	using namespace pbd::practice::reference;
	std::map<std::uint32_t, std::uint32_t> words;
	constexpr std::uint32_t bank = 0x20000000, moves = 0x21000000, commands = 0x22000000,
							reactions = 0x23000000, conditions = 0x24000000, requirements = 0x25000000, extra = 0x26000000;
	words[bank + 0x1e0] = moves;
	words[bank + 0x1e4] = 3;
	words[bank + 0x1b0] = commands;
	words[bank + 0x1b4] = 3;
	words[bank + 0x188] = reactions;
	words[bank + 0x18c] = 1;
	words[bank + 0x198] = conditions;
	words[bank + 0x19c] = 1;
	words[bank + 0x190] = requirements;
	words[bank + 0x194] = 1;
	words[bank + 0x1c0] = extra;
	words[bank + 0x1c4] = 1;
	words[extra] = 0x80;
	words[requirements] = 327u << 16;
	words[conditions] = requirements;
	words[conditions + 8] = reactions;
	words[reactions + 0x34] = 2u << 16;
	words[reactions + 0x48] = 1u << 16;
	for (std::uint32_t side = 0; side < 3; ++side)
	{
		const auto allocation = moves + side * 0x4c, command = commands + side * 24;
		words[allocation + 0x10] = side ? 0u : 1u;
		words[allocation + 0x14] = command;
		words[allocation + 0x20] = conditions;
		words[allocation + 0x24] = 60u << 16;
		words[allocation + 0x30] = 0;
		words[allocation + 0x44] = (10u << 16) | 11u;
		words[command] = 0x80000000;
		words[command + 8] = 0x80010000;
		words[command + 12] = extra;
		words[command + 20] = 0x50;
		words[command + 16] = ((side == 0 ? 30u : side == 1 ? 20u :
															  40u)
								  << 16) |
		                      255u;
	}
	const auto word = [&](std::uint32_t at)
	{
		const auto found = words.find(at);
		return found == words.end() ? ~0u : found->second;
	};
	const auto half = [&](std::uint32_t at)
	{
		return (word(at & ~3u) >> ((at & 2) ? 0 : 16)) & 65535u;
	};
	const auto decoded = pbd::move_list::read_timing(bank, moves, word, half);
	check(decoded.startup == 10u && decoded.active == 2u && decoded.recovery == 19u && decoded.on_block == 0 && decoded.on_hit == 20,
		"bounded native tables establish the reference without a published-number lookup");
	words[moves + 0x10] = 0;
	const auto changed_level = pbd::move_list::read_timing(bank, moves, word, half);
	check(changed_level.startup == decoded.startup && changed_level.on_block == decoded.on_block && changed_level.on_hit == decoded.on_hit,
		"an attack window still establishes timing when a property supplies the hit level later");
	words[moves + 0x44] = 0;
	check(!pbd::move_list::read_timing(bank, moves, word, half).startup,
		"a move without an attack window cannot acquire startup from a hit level");
	words[moves + 0x44] = (10u << 16) | 11u;
	words[moves + 0x10] = 1;
	words[requirements] = 326u << 16;
	check(!pbd::move_list::read_timing(bank, moves, word, half).on_block, "conditional hit records never become an unconditional block reference");
	words[requirements] = 327u << 16;
	words[reactions + 0x34] = 0x80010000;
	check(!pbd::move_list::read_timing(bank, moves, word, half).on_hit && pbd::move_list::read_timing(bank, moves, word, half).on_block == 0,
		"reaction aliases stay unavailable independently of the valid block branch");
	words[commands] = 0;
	const auto automatic = pbd::move_list::read_timing(bank, moves, word, half);
	check(automatic.startup == 10u && !automatic.recovery && !automatic.on_block,
		"an automatic transition before the terminal can alter timing and never becomes fixed recovery");
	words[bank + 0x1e4] = ~0u;
	check(!pbd::move_list::read_timing(bank, moves, word, half).startup, "an oversized allocation bank cannot establish reference data");
}
