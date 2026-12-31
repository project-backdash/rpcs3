#pragma once

#include "Emu/PBD/core/practice/pbd_move_data.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_model.h"

namespace pbd::practice::reference
{
	// Whiff tracking needs a fixed return to standing at or after the last active frame. A return on that frame
	// counts too, even though the recovery lasts zero frames.
	template <class Word, class Half>
	bool has_recovery(std::uint32_t bank, std::uint32_t move, Word word, Half half)
	{
		using u32 = std::uint32_t;
		if (!move_data::moveset_address(bank) || !move_data::contains(bank, move_data::moves, move, word))
			return false;
		const u32 first = half(move + move_field::attack_first), last = half(move + move_field::attack_last);
		const u32 length = half(move + move_field::length);
		if (!frames::attack_window(first, last, length) || length > 32767 || word(move + move_field::properties) != 0)
			return false;

		// An automatic transition or a jump to another cancel list can change when the move ends.
		u32 command = word(move + move_field::cancels);
		for (unsigned index = 0; index < 256; ++index, command += cancel_field::bytes)
		{
			if (!move_data::is_cancel(bank, command, word))
				return false;
			const u32 input = word(command);
			if (input == move_data::end_input)
			{
				// The option word of an ordinary move's last cancel.
				constexpr u32 plain_end = 0x50;
				if (!move_data::enters_plainly(bank, command, word) || half(command + cancel_field::option) != plain_end)
					return false;
				const u32 end = half(command + cancel_field::first);
				return last <= end && end <= length && end <= half(command + cancel_field::last) &&
				       half(command + cancel_field::target) == move_data::standing;
			}
			if (!input || half(command) >= move_data::cancel_end)
				return false;
		}
		return false;
	}
} // namespace pbd::practice::reference
