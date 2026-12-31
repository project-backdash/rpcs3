#pragma once

#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <algorithm>
#include <cstdint>
#include <span>

// The balance word of the player's profile. It is written once per boot, at the first character select of Versus or
// Practice, and on every frame of the costume editor. The word lies in the game's save as it stands in memory: the
// emulator writes no save, but one that the game makes later in the same run carries it. The costume editor refuses every
// save (custom_editor::blocks_saves).
namespace pbd::fight_money
{
	using u8 = std::uint8_t;
	using u32 = std::uint32_t;
	// The largest value the game stores in a balance word, and the one written here.
	inline constexpr u32 balance_limit = 999999999;
	inline constexpr u32 profile_offset = 0x400, money_offset = profile_offset + 8;
	inline constexpr std::array<u32, 3> saves{setup_digest::save_image,
		setup_digest::records + setup_digest::record_save,
		setup_digest::records + setup_digest::record_stride + setup_digest::record_save};
	inline constexpr std::array<u8, 4> limit_bytes{0x3b, 0x9a, 0xc9, 0xff};
	// The balance word at money_offset; the game clamps its writes to `balance_limit`. No checksum covers it.
	inline constexpr u32 save_magic = 0x0132406d, profile_magic = 765, profile_size = 0x29a0;

	// The player cards. The select's item shop reads the card's balance word, which the select confirm copies from
	// the profile.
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

	// Only a save that is not there yet is looked for again. Anything else is final for the boot.
	constexpr bool settled(status state) noexcept
	{
		return state != status::waiting;
	}

	// Preflight every initialized save before the first write. Empty side records have not entered VS yet; the game
	// fills them from the updated main save when they do. Every write is confined to that save's four-byte balance.
	template <class Read, class Writable, class Write>
	result write_balances(bool pinned, Read&& read, Writable&& writable, Write&& write)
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
				be32(profile.data() + 4) != profile_size || amount > balance_limit)
				return {status::refused};
			++out.profiles;
			change[i] = amount != balance_limit;
			if (change[i] && !writable(saves[i] + money_offset, 4))
				return {status::refused};
		}
		std::array<std::array<u8, 4>, saves.size()> before{};
		for (std::size_t i = 0; i < saves.size(); ++i)
		{
			if (!change[i])
				continue;
			const auto address = saves[i] + money_offset;
			std::array<u8, 4> after{};
			const bool saved = read(address, std::span<u8>(before[i]));
			if (saved && write(address, std::span<const u8>(limit_bytes)) &&
				read(address, std::span<u8>(after)) && after == limit_bytes)
			{
				++out.writes;
				continue;
			}
			// The last word may be torn. Try every earlier write even if restoring one copy fails.
			out.state = status::refused;
			out.writes = 0;
			for (std::size_t j = saved ? i + 1 : i; j > 0; --j)
			{
				const auto index = j - 1;
				if (!change[index])
					continue;
				const auto target = saves[index] + money_offset;
				write(target, std::span<const u8>(before[index]));
				if (!read(target, std::span<u8>(after)) || after != before[index])
					++out.writes;
			}
			break;
		}
		return out;
	}

	// Writes one card's balance word as write_balances() writes its profile's. True when the card holds the value
	// afterwards; `writes` counts a word that differed. Only the card's four balance bytes are read or written.
	template <class Read, class Write>
	bool write_card(u32 side, Read&& read, Write&& write, u32& writes)
	{
		std::array<u8, 4> held{};
		if (!read(card_money(side), std::span<u8>(held)))
			return false;
		if (held == limit_bytes)
			return true;
		const auto before = held;
		if (!write(card_money(side), std::span<const u8>(limit_bytes)) || !read(card_money(side), std::span<u8>(held)) ||
			held != limit_bytes)
		{
			write(card_money(side), std::span<const u8>(before));
			return false;
		}
		++writes;
		return true;
	}
} // namespace pbd::fight_money
