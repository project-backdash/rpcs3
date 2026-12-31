#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_reference.h"

#include <cstdint>
#include <map>

using pbd::test::check;

PBD_TEST(PbdPracticeReference, WhiffRequiresAFixedReturnToStanding)
{
	using u32 = std::uint32_t;
	constexpr u32 bank = 0x20000000, move = 0x21000000, command = 0x22000000, extra = 0x26000000;
	std::map<u32, u32> words;
	words[bank + 0x1e0] = move;
	words[bank + 0x1e4] = 1;
	words[bank + 0x1b0] = command;
	words[bank + 0x1b4] = 1;
	words[bank + 0x1c0] = extra;
	words[bank + 0x1c4] = 1;
	words[extra] = 0x80;
	words[move + 0x10] = 1;
	words[move + 0x14] = command;
	words[move + 0x24] = 60u << 16;
	words[move + 0x30] = 0;
	words[move + 0x44] = (10u << 16) | 11u;
	words[command] = 0x80000000;
	words[command + 8] = 0x80010000;
	words[command + 12] = extra;
	words[command + 16] = (30u << 16) | 255u;
	words[command + 20] = 0x50;
	const auto word = [&](u32 at)
	{
		const auto found = words.find(at);
		return found == words.end() ? ~0u : found->second;
	};
	const auto half = [&](u32 at)
	{
		return (word(at & ~3u) >> ((at & 2) ? 0 : 16)) & 65535u;
	};
	const auto known = [&]
	{
		return pbd::practice::reference::has_recovery(bank, move, word, half);
	};
	check(known(), "a plain standing terminal gives a fixed recovery without reaction data");
	words[move + 0x10] = 0;
	check(known(), "an attack window still establishes recovery when a property supplies the hit level later");
	words[move + 0x44] = 0;
	check(!known(), "a move without an attack window has no whiff recovery");
	words[move + 0x44] = (10u << 16) | 11u;
	words[command + 16] = (10u << 16) | 255u;
	check(!known(), "an endpoint before the last active frame is not recovery");
	words[command + 16] = (11u << 16) | 255u;
	check(known(), "zero frames of recovery still give a known endpoint");
	words[command + 8] = 0x80040000;
	check(!known(), "a floor terminal cannot establish standing recovery");
	words[command + 8] = 0x80010000;
	words[move + 0x30] = 0x24000000;
	check(!known(), "a timing script can change the endpoint");
	words[move + 0x30] = 0;
	words[command] = 0;
	check(!known(), "an automatic transition can change the endpoint");
	words[command] = 0x80000000;
	words[bank + 0x1e4] = ~0u;
	check(!known(), "an oversized allocation bank cannot establish recovery");
}
