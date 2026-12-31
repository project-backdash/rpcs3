#pragma once

#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <cstdint>
#include <initializer_list>

// The tables of a loaded moveset, whose records pbd_actor_layout.h lays out, and the codes its cancels use. Memory is read
// through the caller's functions, and every address is checked before it is followed.
namespace pbd::move_data
{
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;

	constexpr bool moveset_address(u32 address) noexcept
	{
		return address >= supported_game::data_block.begin && address <= 0x7ffffd00;
	}

	// Whether `count` records of `bytes` each, at most `limit` of them, can lie at `address`.
	constexpr bool fits(u32 address, u32 count, u32 bytes, u32 limit) noexcept
	{
		return address >= supported_game::data_block.begin && count && count <= limit && u64{address} + u64{count} * bytes <= 0x80000000;
	}

	// One table: the word of the moveset's header that points to it, with its count in the word after, the size of a record
	// and a count no moveset comes near.
	struct table
	{
		u32 header, bytes, limit;
	};
	inline constexpr table moves{moveset_field::moves, move_field::bytes, 8192};
	inline constexpr table cancels{moveset_field::cancels, cancel_field::bytes, 65536};
	inline constexpr table group_cancels{moveset_field::group_cancels, cancel_field::bytes, 65536};
	inline constexpr table requirements{moveset_field::requirements, moveset_field::requirement_bytes, 65536};
	inline constexpr table extras{moveset_field::extras, 4, 4096};
	inline constexpr table properties{moveset_field::properties, property_field::bytes, 65536};

	// Whether `address` is a record of the table.
	template <class Word>
	bool contains(u32 moveset, const table& in, u32 address, Word word)
	{
		const u32 begin = word(moveset + in.header), count = word(moveset + in.header + 4);
		return fits(begin, count, in.bytes, in.limit) && address >= begin && u64{address} < u64{begin} + u64{count} * in.bytes &&
		       (address - begin) % in.bytes == 0;
	}
	template <class Word>
	bool is_cancel(u32 moveset, u32 address, Word word)
	{
		return contains(moveset, cancels, address, word) || contains(moveset, group_cancels, address, word);
	}

	// Direction codes that steer the walk over a move's cancels: the last one, a jump into a group of cancels and the way
	// back. From first_sequence on a code names a sequence of inputs.
	inline constexpr u16 cancel_end = 0x8000, group_jump = 0x8005, group_return = 0x8006, first_sequence = 0x8007;
	// The input word of the last cancel, which the move takes when it runs out.
	inline constexpr u32 end_input = u32{cancel_end} << 16;
	// A cancel is taken when option 0x40 is set and 0x02 is not; the others only have side effects. 0x01 matches it without
	// reading input.
	inline constexpr u16 option_unread = 0x01, option_skipped = 0x02, option_taken = 0x40;
	constexpr bool is_taken(u32 option) noexcept
	{
		return (option & (option_taken | option_skipped)) == option_taken;
	}
	// Walks a move's cancels in the game's order, through the groups they jump into, and gives `visit` every cancel that is
	// taken, with its input; a visit that returns true ends the walk. Returns the last cancel, or 0 when the walk was ended
	// or the list cannot be followed.
	template <class Word, class Half, class Visit>
	u32 walk_cancels(u32 moveset, u32 move, Word word, Half half, Visit visit)
	{
		u32 command = word(move + move_field::cancels), resume = 0;
		for (unsigned index = 0; index < 1024; ++index)
		{
			if (!is_cancel(moveset, command, word))
				return 0;
			const u32 input = word(command), head = input >> 16;
			if (input == end_input)
				return resume ? 0 : command;
			if (head == group_jump && !resume)
			{
				resume = command + cancel_field::bytes;
				command = word(moveset + moveset_field::group_cancels) + half(command + cancel_field::target) * cancel_field::bytes;
				continue;
			}
			if (head == group_return)
			{
				if (!resume)
					return 0;
				command = resume;
				resume = 0;
				continue;
			}
			if (head < cancel_end && is_taken(half(command + cancel_field::option)) && visit(command, input))
				return 0;
			command += cancel_field::bytes;
		}
		return 0;
	}
	// The requirement that ends a list.
	inline constexpr u16 requirement_end = 327;
	// The extra word of a cancel whose target starts on its first frame.
	inline constexpr u32 plain_entry = 0x80;
	// The class an extra word gives the move it enters. The game commits a pair together: the holder's move with pair_holder
	// and the partner's reaction with pair_held, which no cancel carries.
	inline constexpr u32 entry_class = 0x3c00, pair_holder = 0x1800, pair_held = 0x1c00;
	// Whether the cancel's extra word is the plain one.
	template <class Word>
	bool enters_plainly(u32 bank, u32 cancel, Word word)
	{
		const u32 extra = word(cancel + cancel_field::extra);
		return contains(bank, extras, extra, word) && word(extra) == plain_entry;
	}

	// A target from first_alias on stands for whatever move the moveset gives that purpose, standing and crouching among
	// them.
	inline constexpr u32 first_alias = 0x8000, standing = 0x8001, crouching = 0x8002;
	constexpr bool is_alias(u32 target) noexcept
	{
		return target >= first_alias && target < first_alias + moveset_field::alias_count;
	}
	// The aliases of the moves in which a fighter lies on the floor.
	constexpr bool is_floor_alias(u32 target) noexcept
	{
		return (target >= 0x8004 && target <= 0x800e) || target == 0x8017;
	}
	// The number of the move an alias stands for.
	template <class Word>
	u32 alias_move(u32 moveset, u32 alias, Word word)
	{
		return word(moveset + moveset_field::aliases + (alias - first_alias) * 4);
	}
	// The record of the move a target leads to, 0 when it leads to none.
	template <class Word>
	u32 target_move(u32 moveset, u32 target, Word word)
	{
		if (is_alias(target))
			target = alias_move(moveset, target, word);
		const u32 begin = word(moveset + moves.header), count = word(moveset + moves.header + 4);
		return target < count && fits(begin, count, moves.bytes, moves.limit) ? begin + target * moves.bytes : 0;
	}
	// The caller has located the running record in one of the two banks. If the selection register differs,
	// require the actor's running bank and resolved target (including a floor alias) to identify that same record.
	template <class Word, class Half>
	bool committed_move(u32 actor, u32 bank, u32 move, u32 selected, Word word, Half half)
	{
		return selected == move || (word(actor + actor_field::move_moveset) == bank &&
									   target_move(bank, half(actor + actor_field::move_target), word) == move);
	}
	// The stance a target returns the fighter to: standing or crouching, by its own alias or by another that stands for the
	// same move, and 0 for any other move.
	template <class Word>
	u32 stance_of(u32 moveset, u32 target, Word word)
	{
		if (target == standing || target == crouching)
			return target;
		if (!is_alias(target))
			return 0;
		const u32 move = alias_move(moveset, target, word);
		if (move >= moves.limit)
			return 0;
		for (const u32 stance : {standing, crouching})
			if (move == alias_move(moveset, stance, word))
				return stance;
		return 0;
	}
} // namespace pbd::move_data
