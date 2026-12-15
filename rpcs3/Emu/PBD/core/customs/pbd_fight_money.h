#pragma once

#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <algorithm>
#include <cstdint>
#include <span>

namespace pbd::fight_money
{
	using u8 = std::uint8_t;
	using u32 = std::uint32_t;
	inline constexpr u32 maximum = 999999999;
	inline constexpr u32 profile_offset = 0x400, money_offset = profile_offset + 8;
	inline constexpr std::array<u32, 3> saves{setup_digest::save_image,
		setup_digest::records + setup_digest::record_save,
		setup_digest::records + setup_digest::record_stride + setup_digest::record_save};
	inline constexpr std::array<u8, 4> maximum_bytes{0x3b, 0x9a, 0xc9, 0xff};
	// The balance word at money_offset; the game clamps writes to `maximum`. No checksum covers it.
	inline constexpr u32 save_magic = 0x0132406d, profile_magic = 765, profile_size = 0x29a0;

	// The player cards. The select's item shop spends the card's balance, which the select confirm copies from the
	// profile.
	inline constexpr u32 cards = pbd::supported_game::player_records, card_stride = pbd::supported_game::player_record_stride,
						 card_money_offset = 0x114;
	constexpr u32 card_money(u32 side) noexcept
	{
		return cards + side * card_stride + card_money_offset;
	}

	enum class status
	{
		waiting,
		refused,
		applied
	};
	struct result
	{
		status state = status::waiting;
		u32 profiles = 0, writes = 0;
	};
	using pbd::bytes::be32;

	// Preflight every initialized save before the first write. Empty side records have not entered VS yet; the game
	// fills them from the updated main save when they do. Every write is confined to that save's four-byte balance.
	template <class Read, class Writable, class Write>
	result maximise(bool pinned, Read&& read, Writable&& writable, Write&& write)
	{
		if (!pinned)
			return {status::refused};
		std::array<bool, saves.size()> change{};
		result out{status::applied};
		for (std::size_t i = 0; i < saves.size(); ++i)
		{
			std::array<u8, 4> magic{};
			std::array<u8, 12> profile{};
			if (!read(saves[i], std::span<u8>(magic)) || !read(saves[i] + profile_offset, std::span<u8>(profile)))
				return {status::refused};
			if (be32(magic.data()) == 0 && std::all_of(profile.begin(), profile.end(), [](u8 value)
											   {
												   return value == 0;
											   }))
			{
				if (i == 0)
					return {status::waiting};
				continue;
			}
			const auto amount = be32(profile.data() + 8);
			if (be32(magic.data()) != save_magic || be32(profile.data()) != profile_magic ||
				be32(profile.data() + 4) != profile_size || amount > maximum)
				return {status::refused};
			++out.profiles;
			change[i] = amount != maximum;
			if (change[i] && !writable(saves[i] + money_offset, 4))
				return {status::refused};
		}
		for (std::size_t i = 0; i < saves.size(); ++i)
			if (change[i])
			{
				std::array<u8, 4> after{};
				if (!write(saves[i] + money_offset, std::span<const u8>(maximum_bytes)) ||
					!read(saves[i] + money_offset, std::span<u8>(after)) || after != maximum_bytes)
					return {status::refused, out.profiles, out.writes};
				++out.writes;
			}
		return out;
	}

	// Gives one card the balance its profile holds after maximise(): the maximum. True when the card holds it afterwards;
	// `writes` counts a balance that had to be written. Only the card's four balance bytes are read or written.
	template <class Read, class Write>
	bool fill_card(u32 side, Read&& read, Write&& write, u32& writes)
	{
		std::array<u8, 4> held{};
		if (!read(card_money(side), std::span<u8>(held)))
			return false;
		if (held == maximum_bytes)
			return true;
		if (!write(card_money(side), std::span<const u8>(maximum_bytes)) || !read(card_money(side), std::span<u8>(held)) ||
			held != maximum_bytes)
			return false;
		++writes;
		return true;
	}
} // namespace pbd::fight_money
