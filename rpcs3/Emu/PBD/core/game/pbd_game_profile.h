#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// Each player's name, rank and PLAYER DATA in the per-side records the game draws in the fight and on the VS screen.
// Display only: nothing that reads them draws randomness, and the sync check does not hash them.
namespace pbd::game_profile
{
	using u8 = std::uint8_t;
	using u32 = std::uint32_t;

	inline constexpr u32 records = pbd::supported_game::player_records;
	inline constexpr u32 record_stride = pbd::supported_game::player_record_stride;
	// The name: UTF-16 big-endian code units, at most 20, ended by a zero unit when shorter. The name drawing reads 20 units,
	// drops trailing spaces and draws the game's blank-name text instead when nothing else is left.
	inline constexpr u32 name_offset = 0x134;
	inline constexpr std::size_t name_units = 20;
	// At most this many characters are written: the width the game's online mode gives a PSN online ID (16 characters, widened
	// into the same kind of buffer), which the lobby's own limit for a name matches.
	inline constexpr std::size_t shown_units = 16;
	// The rank: one byte, the game's rank index from 0 to 36; ranks 34, 35 and 36 draw one plate. The end-of-match clamp turns
	// a value above 36 into 0, and the rank drawing shows rank 0 for one above 36 as well.
	inline constexpr u32 rank_offset = 0x11c;
	inline constexpr u32 rank_count = 37;

	// The PLAYER DATA bar under each life bar: the games the record has won and lost, two big-endian words. In VS only the
	// bar reads them and works out the percentage itself; the game never adds a VS game to them and caps both at record_max.
	inline constexpr u32 wins_offset = 0x108;
	inline constexpr u32 losses_offset = 0x10c;
	inline constexpr u32 record_max = 99999;

	// One side's PLAYER DATA numbers.
	struct record
	{
		u32 wins = 0, losses = 0;
		bool operator==(const record&) const = default;
	};

	inline constexpr u32 name_address(u32 side) noexcept
	{
		return records + side * record_stride + name_offset;
	}
	inline constexpr u32 rank_address(u32 side) noexcept
	{
		return records + side * record_stride + rank_offset;
	}
	inline constexpr u32 wins_address(u32 side) noexcept
	{
		return records + side * record_stride + wins_offset;
	}
	inline constexpr u32 losses_address(u32 side) noexcept
	{
		return records + side * record_stride + losses_offset;
	}

	// A count from before a set with games added on top, capped where the game caps its own.
	inline constexpr u32 shown(u32 base, u32 added) noexcept
	{
		return base >= record_max || added >= record_max - base ? record_max : base + added;
	}

	// The 8 bytes at wins_address: the wins, then the losses, each a big-endian word, each capped at record_max.
	inline std::array<u8, 8> encode_record(const record& value) noexcept
	{
		std::array<u8, 8> out{};
		const std::array<u32, 2> words{shown(value.wins, 0), shown(value.losses, 0)};
		for (std::size_t word = 0; word < words.size(); ++word)
			for (std::size_t byte = 0; byte < 4; ++byte)
				out[word * 4 + byte] = static_cast<u8>(words[word] >> (24 - 8 * byte));
		return out;
	}

	// Both sides' PLAYER DATA as one FNV-1a word, announced at each scene barrier; the bars change only to numbers both
	// PCs announced.
	inline u32 records_word(const std::array<std::optional<record>, 2>& shown) noexcept
	{
		u32 hash = 0x811c9dc5u;
		const auto mix = [&](u8 byte)
		{
			hash = (hash ^ byte) * 0x01000193u;
		};
		for (const auto& side : shown)
		{
			mix(side ? 1 : 0);
			for (const u8 byte : encode_record(side.value_or(record{})))
				mix(byte);
		}
		return hash;
	}

	// A rank the game draws as given; anything else draws rank 0, as the game treats it.
	inline constexpr u8 rank_byte(u32 rank) noexcept
	{
		return rank < rank_count ? static_cast<u8>(rank) : 0;
	}

	// Extend the existing display word only for per-character tables. Fixed picks retain their original word.
	inline u32 profiles_word(const std::array<std::optional<record>, 2>& displayed_records, const std::array<std::optional<u32>, 2>& ranks) noexcept
	{
		u32 hash = records_word(displayed_records);
		if (ranks[0] || ranks[1])
			for (const auto& rank : ranks)
			{
				hash = (hash ^ (rank ? 1u : 0u)) * 0x01000193u;
				hash = (hash ^ rank_byte(rank.value_or(0))) * 0x01000193u;
			}
		return hash;
	}

	// A disagreement clears table-backed plates to rank 0, preserving the identity ranks of fixed picks.
	inline std::array<std::optional<u32>, 2> agreed_ranks(std::array<std::optional<u32>, 2> ranks, bool agreed) noexcept
	{
		if (!agreed)
			for (auto& rank : ranks)
				if (rank)
					rank = 0;
		return ranks;
	}

	// Whether a scene barrier may change PLAYER DATA: not from the end of the VS screen to the end of the fight, so the
	// screen, fight and recording agree.
	inline constexpr bool records_may_change(u32 scene) noexcept
	{
		return scene != 11 && scene != 12 && scene != 16 && scene != 17;
	}

	// Per-side result rows: stake and change words that select the promotion, demotion and rank-up screens.
	inline constexpr u32 results = 0x106c9d24;
	inline constexpr u32 result_stride = 0x3c;
	inline constexpr u32 stake_offset = 0x08;
	inline constexpr u32 change_offset = 0x0c;
	inline constexpr u32 bonus_offset = 0x10;
	inline constexpr u32 stake_none = 0, stake_promotion = 1, stake_demotion = 2;
	inline constexpr u32 change_promoted = 1;
	// The side the game names as the last game's winner. The next game's random draws
	// depend on it, so the rank screens read it and never write it.
	inline constexpr u32 previous_winner = pbd::replay_memory::previous_game_flow[1];
	// The winner bytes the round-result handler writes at match end, computed from the two round counts alone.
	inline constexpr u32 winner_bytes = 0x1008ebd5;

	inline constexpr u32 stake_address(u32 side) noexcept
	{
		return results + side * result_stride + stake_offset;
	}
	inline constexpr u32 change_address(u32 side) noexcept
	{
		return results + side * result_stride + change_offset;
	}

	// Whether the fight draws a plate for `side`, from the three words above: the life-bar drawing's test, for a game outside
	// the arcade modes 2, 3 and 10 (Practice is mode 10 and draws none).
	inline constexpr bool plate_drawn(u32 mode, u32 players_word, u32 humans, u32 side) noexcept
	{
		return mode != 2 && mode != 3 && mode != 10 && players_word != 0 && side < 2 && ((humans >> side) & 1) != 0;
	}

	// The record's name field: printable ASCII as big-endian UTF-16, leading spaces dropped, because the font draws per
	// code unit.
	inline std::array<u8, name_units * 2> encode_name(std::string_view text) noexcept
	{
		std::array<u8, name_units * 2> out{};
		std::size_t units = 0;
		for (const char c : text)
		{
			const auto byte = static_cast<unsigned char>(c);
			if (byte < 0x20 || byte > 0x7e || (byte == ' ' && units == 0))
				continue;
			if (units == shown_units)
				break;
			out[units * 2 + 1] = byte;
			units++;
		}
		return out;
	}
} // namespace pbd::game_profile
