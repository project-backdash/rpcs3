#pragma once

#include "pbd_versus.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/emulator/customs/pbd_costume_select.h"

namespace pbd::versus
{
	// Compose the costume row after the director, before a port word reaches cellPad.
	inline std::optional<pbd::costume_select::result> step_costume(pbd::costume_select::row& row,
		const pbd::hidden_selection::tables& tables, const frame& f, const view& shown, output& out, unsigned side,
		const std::vector<std::uint8_t>& looks = {})
	{
		// An engaged word, including zero, means the director owns this port until release.
		if (shown.setup[side].open || f.devices[side].empty() || out.words[side])
			return {};
		const auto choice = row.sample(f.players[side], f.words[side], false, [&]
			{
				return &tables;
			},
			[&]
			{
				return pbd::custom_wire::choices(looks, f.players[side].base_character);
			});
		if (choice.word && !choice.controller_setup)
		{
			out.words[side] = choice.word;
			out.hidden[side] = out.added[side] = 0;
		}
		return choice;
	}
} // namespace pbd::versus
