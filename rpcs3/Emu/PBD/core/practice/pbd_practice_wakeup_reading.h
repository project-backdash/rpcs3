#pragma once

#include "Emu/PBD/core/practice/pbd_move_data.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_model.h"
#include "Emu/PBD/core/practice/pbd_practice_wakeup.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

#include <algorithm>

namespace pbd::practice
{
	namespace detail
	{
		// Whether `accept` takes the target of a cancel that waits for input and is open on frame `cursor` of a move, 0 for
		// any frame. `end` becomes the last cancel's target when the walk gets there while it is open.
		template <class Word, class Half, class Accept>
		bool find_input(std::uint32_t bank, std::uint32_t move, std::uint32_t cursor, Word word, Half half, Accept accept, std::optional<std::uint32_t>& end)
		{
			const auto open = [&](std::uint32_t command)
			{
				return !cursor || (half(command + cancel_field::first) <= cursor && half(command + cancel_field::last) >= cursor);
			};
			bool found = false;
			const std::uint32_t last = move_data::walk_cancels(bank, move, word, half, [&](std::uint32_t command, std::uint32_t input)
				{
					found = input && open(command) && accept(half(command + cancel_field::target));
					return found;
				});
			if (last && open(last) && (!cursor || half(last + cancel_field::first)))
				end = half(last + cancel_field::target);
			return found;
		}

		// The same for a move on the floor. While its end is open, the inputs of the move it ends in are read too, and
		// `entering` becomes that move's alias if they are what is taken and the fighter lies in it.
		template <class Word, class Half, class Accept>
		bool find_floor_input(std::uint32_t bank, std::uint32_t move, std::uint32_t cursor, Word word, Half half, Accept accept, std::uint32_t& entering)
		{
			std::optional<std::uint32_t> end, end_of_next;
			if (find_input(bank, move, cursor, word, half, accept, end))
				return true;
			const std::uint32_t next = end ? move_data::target_move(bank, *end, word) : 0;
			if (!next || !find_input(bank, next, cursor ? 1 : 0, word, half, accept, end_of_next))
				return false;
			if (move_data::is_floor_alias(*end))
				entering = *end;
			return true;
		}

		constexpr ground_position lying_position(std::uint32_t floor_alias) noexcept
		{
			switch (floor_alias)
			{
			case 0x8004:
			case 0x8006:
			case 0x8007: return ground_position::face_up_feet_toward;
			case 0x8005: return ground_position::face_up_feet_away;
			default: return ground_position::face_down_feet_toward;
			}
		}
	} // namespace detail

	// How a fighter lies, stands or gets up. The game's own dummy gets up while lying_flag is set, whatever move it is
	// in; the aliases of the move only tell which attacks it has on the ground.
	template <class Word, class Half>
	std::optional<wakeup_observation> dummy_read_wakeup(unsigned side, Word word, Half half)
	{
		constexpr std::array<std::uint32_t, 2> actors{game_address::actor(0), game_address::actor(1)};
		if (side >= actors.size())
			return {};
		const auto actor = actors[side], opponent = actors[1 - side];
		if (word(actor + actor_field::opponent) != opponent || word(opponent + actor_field::opponent) != actor)
			return {};
		const std::uint32_t allocation = word(actor + actor_field::move), bank = word(actor + actor_field::moveset);
		const auto from = [&](std::uint32_t moveset)
		{
			return move_data::moveset_address(moveset) && move_data::contains(moveset, move_data::moves, allocation, word);
		};
		// A thrown fighter lies in the thrower's moves.
		const bool own = from(bank);
		const std::uint32_t owner = own ? bank : word(opponent + actor_field::moveset);
		if (!move_data::moveset_address(bank) || (!own && !from(owner)))
			return {};
		wakeup_observation out;
		out.allocation = allocation;
		out.counter = word(game_address::battle_counter);
		const std::uint32_t flags = word(actor + actor_field::live_flags);
		if (out.counter == ~0u || flags == ~0u)
			return {};
		const std::uint32_t number = (allocation - word(owner + moveset_field::moves)) / move_field::bytes;
		const auto runs = [&](std::uint32_t alias)
		{
			return move_data::alias_move(owner, alias, word) == number;
		};
		out.knocked_down = frames::knocked_down(flags);
		out.on_floor = (flags & frames::lying_flag) != 0;
		if (!out.on_floor)
		{
			out.standing = own && word(actor + actor_field::state) == 0 && word(actor + actor_field::queued_move) == 0 &&
			               (runs(move_data::standing) || runs(move_data::crouching));
			return out;
		}

		const std::uint32_t cursor = half(actor + actor_field::frame), direction = half(actor + actor_field::frame_direction);
		const std::uint32_t length = half(allocation + move_field::length);
		const bool runs_forward = direction > 0 && direction <= 0x7fff && cursor > 0 && length <= 0x7fff && cursor <= length;
		std::uint32_t entering = 0;
		const auto any = [](std::uint32_t)
		{
			return true;
		};
		const bool takes_input = runs_forward && detail::find_floor_input(owner, allocation, cursor, word, half, any, entering);
		bool resting = false;
		for (std::uint32_t alias = move_data::first_alias; alias < move_data::first_alias + moveset_field::alias_count; ++alias)
		{
			if (!move_data::is_floor_alias(alias) || (!runs(alias) && entering != alias))
				continue;
			resting = own && runs(alias);
			out.position = detail::lying_position(alias);
			// While the fighter is still landing, its move's inputs are the landing techs. Those of the get-up wait for the
			// move it lies in.
			out.actionable = takes_input;
			break;
		}
		if (resting)
			return out;
		// Side rolls and some face-down get-ups keep lying_flag: a move that an input leads to from one of these floor moves
		// is a get-up, while a move that follows by itself is not.
		constexpr std::array<std::uint32_t, 6> floor_moves{0x8006, 0x8007, 0x8009, 0x800a, 0x800e, 0x8017};
		const auto response = [&](std::uint32_t target)
		{
			return move_data::target_move(owner, target, word) == allocation;
		};
		out.recovering = std::any_of(floor_moves.begin(), floor_moves.end(), [&](std::uint32_t alias)
			{
				const std::uint32_t move = move_data::target_move(owner, alias, word);
				return move && detail::find_floor_input(owner, move, 0, word, half, response, entering);
			});
		return out;
	}
} // namespace pbd::practice
