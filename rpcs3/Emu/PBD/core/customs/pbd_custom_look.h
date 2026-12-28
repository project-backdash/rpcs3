#pragma once

#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/customs/pbd_custom_catalogue_format.h"
#include "Emu/PBD/core/util/pbd_bytes.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

// A custom look: four items and three colours for one costume, written into the player record's costume block. Both
// PCs, replays and watchers write only what normalise() returns, so every game draws the same bytes.
namespace pbd::custom_look
{
	using u8 = std::uint8_t;
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;
	using s8 = std::int8_t;

	inline constexpr u32 block_size = 0x58, block_count = 3, blocks_size = block_size * block_count;
	inline constexpr u32 equipped_offset = 0x40, colour_offset = 0x54;
	inline constexpr u32 item_slots = 4, colour_parts = 3;
	inline constexpr u16 no_item = 0xffff;
	inline constexpr s8 own_colour = -1;
	// The setup's save as the game loaded it (SYS-DATA from offset 0). Its blocks sit at file 0x820 + fighter * 0x108; entering
	// VS gives each side its own copy of the whole save, from which the select confirm fills the records.
	inline constexpr u32 save_image = pbd::supported_game::save_image, save_blocks_offset = 0x820;

	// The rows character select can put on a fighter. The catalogue's last two are in no costume list.
	inline constexpr u32 selectable_rows = 84;

	struct look
	{
		u32 row = 0;
		std::array<u16, item_slots> items{no_item, no_item, no_item, no_item};
		std::array<s8, colour_parts> colours{own_colour, own_colour, own_colour};
		bool operator==(const look&) const = default;
	};

	constexpr u32 record_address(u32 side) noexcept
	{
		return pbd::game_profile::records + side * pbd::game_profile::record_stride;
	}
	constexpr u32 save_blocks_address(u32 fighter) noexcept
	{
		return save_image + save_blocks_offset + fighter * blocks_size;
	}

	const pbd::custom_catalogue::row* catalogue_row(u32 row) noexcept;

	// Each fighter's aura item (0 none). The aura's colour index (rand() % 28) rides in the high byte of its item id.
	inline constexpr u32 aura_colours = 28;

	// The part (0 head, 1 face, 2 upper, 3 lower) whose list holds `item` for this row. The low byte is the catalogue id; a
	// high byte is a rolled colour, which only the row's fighter's aura carries.
	constexpr std::optional<u32> part_of(const pbd::custom_catalogue::row& row, u16 item) noexcept
	{
		const u32 id = item & 0xffu, colour = u32{item} >> 8;
		if (id >= 128 || (colour && (colour >= aura_colours || row.aura_item != id)))
			return std::nullopt;
		for (u32 part = 0; part < item_slots; ++part)
			if ((row.items[part][id >> 6] >> (id & 63)) & 1)
				return part;
		return std::nullopt;
	}

	// The look both PCs write, or nothing when the game could not show it; the defaults are valid on every row.
	std::optional<look> normalise(const look& wanted) noexcept;

	// What a player shows for a wanted look: the look itself, or that row's defaults when the game could not show it.
	look shown(const look& wanted) noexcept;

	// The three costume blocks for a record: the saved owned lists and colour masks, every costume at its defaults,
	// then `worn` on its row. A default look therefore also clears an earlier record's look.
	std::array<u8, blocks_size> record_blocks(std::span<const u8, blocks_size> saved, const look& worn) noexcept;

	// Puts `worn` into a side's player record. `access(address, data, bytes, write)` copies the game's memory and returns
	// whether it could. True when the record reads back as written.
	template <typename Access>
	bool write_record(Access&& access, u32 side, const look& worn)
	{
		const auto* row = catalogue_row(worn.row);
		std::array<u8, blocks_size> saved{}, held{};
		if (!row || !access(save_blocks_address(row->fighter), saved.data(), blocks_size, false))
			return false;
		auto blocks = record_blocks(saved, worn);
		return access(record_address(side), blocks.data(), blocks_size, true) &&
		       access(record_address(side), held.data(), blocks_size, false) && held == blocks;
	}

	// Read only the selected costume's equipped items and colours. Owned inventory never becomes part of a saved look.
	std::optional<look> read_record(std::span<const u8, blocks_size> blocks, u32 selected) noexcept;

	// The shop's private card owns exactly its fighter's catalogue. Every list is rebuilt, so inventory from another fighter
	// cannot be carried into the editor. The caller keeps these bytes out of the player's save and both side-save copies.
	std::optional<std::array<u8, blocks_size>> shop_blocks(const look& wanted) noexcept;
} // namespace pbd::custom_look
