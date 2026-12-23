#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

// One row per confirmed tick: both fighters as the tick left them, plus the match facts of that tick. It holds the raw
// fields later counting needs (positions, the move and where it is in it, state and guard, life, input as the game
// applied it, the moveset identity), so a question asked later is answered from the rows instead of playing the game
// again. Every field is a copy of guest memory; nothing is derived except the move's index in its table.
//
// Format 2 adds each body's ground place (+0x760/+0x768), from which the battle update works out the ground distance
// between the fighters (0x1008f058), and that distance; +0x0/+0x8 keep the place the current move began.
namespace pbd::tick_rows
{
	using u8 = std::uint8_t;
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;

	inline constexpr u32 format_version = 2;
	inline constexpr u32 fighter_words = 41;
	// Word 0 is the row's place in its file, word 1 the tick, words 2-6 the match facts, then each fighter.
	inline constexpr u32 head_words = 7;
	inline constexpr u32 fact_words = head_words - 2;
	inline constexpr u32 words = head_words + 2 * fighter_words;
	using row = std::array<u32, words>;

	// The match facts read each tick: the ground distance between the fighters and the frame counter after it, and the
	// phase words.
	inline constexpr u32 ground_distance = 0x1008f058;
	inline constexpr u32 frame_counter = 0x1008f05c;
	inline constexpr u32 phase = 0x10093230;
	inline constexpr u32 actor_bytes = pbd::replay_memory::actor_stride;
	// The first 0x200 bytes of a moveset hold its header with the table pointers and counts.
	inline constexpr u32 moveset_header_bytes = 0x200;

	inline u32 be32(const u8* p, u32 at)
	{
		return u32{p[at]} << 24 | u32{p[at + 1]} << 16 | u32{p[at + 2]} << 8 | p[at + 3];
	}

	inline u32 be16(const u8* p, u32 at)
	{
		return u32{p[at]} << 8 | p[at + 1];
	}

	// The index of a move pointer in a moveset's move table, or ~0u when it is not one of its moves.
	inline u32 move_index(u32 pointer, const u8* moveset)
	{
		const u32 table = be32(moveset, 0x1e0), count = be32(moveset, 0x1e4);
		return table && pointer >= table && (pointer - table) % 0x4c == 0 && (pointer - table) / 0x4c < count ? (pointer - table) / 0x4c : ~0u;
	}

	// The words of one fighter from its actor and the headers of its own moveset and of the moveset its move runs from.
	inline std::array<u32, fighter_words> fighter(const u8* a, const u8* own, const u8* running)
	{
		const u32 own_set = be32(a, 0x50), move_set = be32(a, 0xbc);
		return {
			be32(a, 0x0), be32(a, 0x4), be32(a, 0x8), // position x, y (height), z
			be16(a, 0xe) | be16(a, 0x12) << 16,       // facing, side
			be32(a, 0x20),                            // yaw
			be16(a, 0x40) | be16(a, 0x42) << 16,      // fighter, pick row
			be32(a, 0x48),                            // state
			own_set, move_set,
			own ? be32(own, 0x1e0) - own_set : ~0u, own ? be32(own, 0x1e4) : ~0u,                  // own moveset identity
			running ? be32(running, 0x1e0) - move_set : ~0u, running ? be32(running, 0x1e4) : ~0u, // the move's moveset
			be32(a, 0xc4),                                                                         // move
			running ? move_index(be32(a, 0xc4), running) : ~0u,
			be32(a, 0xc0),                                                                  // move entry
			be16(a, 0x96) | be16(a, 0x146) << 16,                                           // cursor, frame direction
			be16(a, 0x15a) | be16(a, 0x310) << 16,                                          // move class, queued class
			be32(a, 0x320),                                                                 // queued move
			be16(a, 0x30e) | be16(a, 0x2d6) << 16,                                          // queued cursor, countdown
			be32(a, 0xcc), be32(a, 0xd0),                                                   // live and kept flags
			be16(a, 0x150) | be16(a, 0x152) << 16,                                          // contact level, guard
			u32{a[0x192]} | u32{a[0x193]} << 8 | u32{a[0x204]} << 16 | u32{a[0x1c4]} << 24, // escape wanted, matched, latch; input facing
			be32(a, 0x6ac), be32(a, 0x6b4),                                                 // life, prior life
			be16(a, 0x6ba) | be16(a, 0x6bc) << 16,                                          // buttons, direction held
			be16(a, 0x6be), be32(a, 0x6c4),                                                 // direction changed, previous held
			be32(a, 0xd4),                                                                  // animation speed
			be32(a, 0x90),                                                                  // rounds won, round marker
			be32(a, 0x6c8),                                                                 // screen x
			be32(a, 0x308), be32(a, 0x324),                                                 // last reaction, reaction result
			be32(a, 0x5c),                                                                  // opponent
			be32(a, 0x5d0),                                                                 // selected contact
			u32{a[0x1c0]} | u32{a[0x1c2]} << 8 | u32{a[0x1c3]} << 16,                       // controller, input side, on right
			be16(a, 0x314) | be16(a, 0x158) << 16,                                          // queued cancel's target, running move's target
			u32{a[0x191]} | be16(a, 0x2d4) << 16,                                           // how the move was queued, input lock count
			be32(a, 0x760), be32(a, 0x768),                                                 // where the body stands: ground x, z
		};
	}

	// A whole row; `facts` are the frame counter, the phase word and the two words read beside it, and the ground distance.
	inline row make(u32 tick, std::span<const u32, fact_words> facts, std::span<const std::array<u32, fighter_words>, 2> fighters)
	{
		row r{};
		r[1] = tick;
		for (u32 i = 0; i < fact_words; ++i)
			r[2 + i] = facts[i];
		for (u32 side = 0; side < 2; ++side)
			for (u32 i = 0; i < fighter_words; ++i)
				r[head_words + side * fighter_words + i] = fighters[side][i];
		return r;
	}
} // namespace pbd::tick_rows
