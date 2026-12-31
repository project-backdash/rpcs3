#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_bytes.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

// One row per readable confirmed tick: both fighters as the tick left them, plus the match facts of that tick. It holds the raw
// fields later counting needs (positions, the move and where it is in it, state and guard, life, input as the game
// applied it, the moveset identity), so a question asked later is answered from the rows instead of playing the game
// again. Every field is a copy of guest memory; nothing is derived except the move's index in its table.
//
// Format 2 adds where each body stands and the ground distance between the two. The base position of format 1 is where the
// fighter's current move began, so a distance worked out from it can be off by a whole move.
namespace pbd::tick_rows
{
	using u8 = std::uint8_t;
	using u32 = std::uint32_t;

	inline constexpr u32 format_version = 2;
	inline constexpr u32 fighter_words = 41;
	// Word 0 is the row's place in its file, word 1 the tick, words 2-6 the match facts, then each fighter.
	inline constexpr u32 head_words = 7;
	inline constexpr u32 fact_words = head_words - 2;
	inline constexpr u32 words = head_words + 2 * fighter_words;
	using row = std::array<u32, words>;

	// The match facts read each tick: the ground distance with the frame counter right after it, and the phase words.
	inline constexpr u32 ground_distance = pbd::game_address::ground_distance;
	inline constexpr u32 frame_counter = pbd::game_address::battle_counter;
	static_assert(frame_counter == ground_distance + 4);
	inline constexpr u32 phase = pbd::game_address::pending_phase;
	inline constexpr u32 actor_bytes = pbd::replay_memory::actor_stride;
	// The first 0x200 bytes of a moveset hold its header with the table pointers and counts.
	inline constexpr u32 moveset_header_bytes = 0x200;

	using pbd::bytes::be32;

	// The words of one fighter from its actor and the headers of its own moveset and of the moveset its move runs from.
	std::array<u32, fighter_words> fighter(const u8* a, const u8* own, const u8* running);

	// A whole row; `facts` are the frame counter, the phase word and the two words read beside it, and the ground distance.
	row make(u32 tick, std::span<const u32, fact_words> facts, std::span<const std::array<u32, fighter_words>, 2> fighters);

	// The row of `tick`, which has just run: both fighters' actors and movesets and the match facts.
	// `read(address, out, bytes)` copies guest memory and returns whether it could. A null moveset is a value the game
	// supplied. A nonzero pointer whose header is gone leaves the tick without a row, as does any other failed read.
	template <typename Read>
	std::optional<row> sample(u32 tick, Read read)
	{
		std::array<std::array<u32, fighter_words>, 2> fighters{};
		for (u32 side = 0; side < 2; ++side)
		{
			std::array<u8, actor_bytes> actor{};
			std::array<u8, moveset_header_bytes> own{}, running{};
			if (!read(pbd::replay_memory::actors + side * actor_bytes, actor.data(), actor_bytes))
				return std::nullopt;
			const u32 own_set = be32(actor.data() + pbd::actor_field::moveset), move_set = be32(actor.data() + pbd::actor_field::move_moveset);
			const u8* const own_header = own_set && read(own_set, own.data(), moveset_header_bytes) ? own.data() : nullptr;
			// A move from the fighter's own set runs from the header just read.
			const u8* const running_header = move_set == own_set                                               ? own_header :
			                                 move_set && read(move_set, running.data(), moveset_header_bytes) ? running.data() :
			                                                                                                    nullptr;
			if ((own_set && !own_header) || (move_set && !running_header))
				return std::nullopt;
			fighters[side] = fighter(actor.data(), own_header, running_header);
		}
		std::array<u8, fact_words * 4> bytes;
		if (!read(ground_distance, bytes.data(), 8) || !read(phase, bytes.data() + 8, 12))
			return std::nullopt;
		const auto word = [&bytes](u32 i)
		{
			return be32(bytes.data() + 4 * i);
		};
		const std::array<u32, fact_words> facts{word(1), word(2), word(3), word(4), word(0)};
		return make(tick, facts, fighters);
	}
} // namespace pbd::tick_rows
