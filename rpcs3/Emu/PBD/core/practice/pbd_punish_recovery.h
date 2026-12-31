#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/practice/pbd_move_data.h"
#include "Emu/PBD/core/practice/pbd_practice_punish.h"

namespace pbd::practice::punish
{
	// Read at the strike application callback only. The selected reaction record is already in +0x324
	// (0x18cd4), but +0x320 can still be empty or hold a cancel. It is not proof of the incoming strike.
	template <class Word, class Half, class Byte>
	popup::recovery read_recovery(const frames::calculator& data, const frames::contact_reading& reading, Word word, Half half, Byte byte,
		unsigned side = 1, const executables::addresses& sites = executables::retail.sites)
	{
		using u32 = std::uint32_t;
		if (side > 1)
			return {};
		const u32 actor = sites.actor(side);
		const auto* path = data.attack_reading(side);
		if (!path || path->path_count > path->path.size() || !reading.attacker_level || frames::throw_hold(reading.attacker_level) ||
			!data.latest[1 - side].move || data.latest[1 - side].move != word(sites.actor(1 - side) + actor_field::move))
			return {};
		const u32 selected = word(actor + actor_field::reaction_result);
		const u32 bank = word(actor + actor_field::moveset), move = word(actor + actor_field::move);
		constexpr auto ground = frames::falling_flag | frames::lying_flag | frames::wall_flag;
		if (!selected || selected == ~0u || !move_data::moveset_address(bank) || bank != word(actor + actor_field::move_moveset) ||
			move != data.latest[side].move || !move_data::contains(bank, move_data::moves, move, word) ||
			half(actor + actor_field::frame_direction) != 1 || (word(actor + actor_field::live_flags) & ground))
			return {};
		// A gap before an automatic second attack is not the end of the action's active frames.
		for (u32 index = 0; index < path->path_count; ++index)
		{
			const u32 next = path->path[index];
			if (!move_data::contains(bank, move_data::moves, next, word) || half(next + move_field::attack_first) != 0)
				return {};
		}
		return {move, half(actor + actor_field::frame), half(move + move_field::attack_last), byte(actor + actor_field::attack_contact)};
	}
} // namespace pbd::practice::punish
