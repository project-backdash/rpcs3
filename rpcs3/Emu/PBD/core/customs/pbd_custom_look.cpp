#include "Emu/PBD/core/customs/pbd_custom_look.h"

namespace pbd::custom_look
{
	namespace
	{
		constexpr bool is_none(u16 item) noexcept
		{
			// The loader skips an id that is zero or negative as a signed half-word.
			return item == 0 || item >= 0x8000;
		}
	} // namespace

	const pbd::custom_catalogue::row* catalogue_row(u32 row) noexcept
	{
		const auto* table = pbd::custom_catalogue::current();
		return table && row < table->size() ? &(*table)[row] : nullptr;
	}

	std::optional<look> normalise(const look& wanted) noexcept
	{
		const auto* row = catalogue_row(wanted.row);
		if (!row || wanted.row >= selectable_rows)
			return std::nullopt;
		look out{wanted.row};
		bool plain = true;
		for (const u16 item : wanted.items)
		{
			if (is_none(item))
				continue;
			const auto part = part_of(*row, item);
			if (!part || out.items[*part] != no_item)
				return std::nullopt;
			out.items[*part] = item;
			plain = false;
		}
		for (u32 part = 0; part < colour_parts; ++part)
		{
			const s8 colour = wanted.colours[part];
			if (colour == own_colour)
				continue;
			if (colour < 0 || colour >= row->colours[part])
				return std::nullopt;
			out.colours[part] = colour;
			plain = false;
		}
		if (!plain && !row->dressable)
			return std::nullopt;
		return out;
	}

	look shown(const look& wanted) noexcept
	{
		return normalise(wanted).value_or(look{wanted.row});
	}

	std::array<u8, blocks_size> record_blocks(std::span<const u8, blocks_size> saved, const look& worn) noexcept
	{
		std::array<u8, blocks_size> out{};
		for (u32 i = 0; i < blocks_size; ++i)
			out[i] = saved[i];
		const auto safe = shown(worn);
		const auto* row = catalogue_row(safe.row);
		for (u32 costume = 0; costume < block_count; ++costume)
		{
			const bool chosen = row && row->costume == costume;
			u8* block = out.data() + costume * block_size;
			for (u32 slot = 0; slot < item_slots; ++slot)
			{
				const u16 item = chosen ? safe.items[slot] : no_item;
				bytes::put_be16(block + equipped_offset + slot * 2, item);
			}
			for (u32 part = 0; part < colour_parts; ++part)
				block[colour_offset + part] = static_cast<u8>(chosen ? safe.colours[part] : own_colour);
		}
		return out;
	}

	std::optional<look> read_record(std::span<const u8, blocks_size> blocks, u32 selected) noexcept
	{
		const auto* row = catalogue_row(selected);
		if (!row || selected >= selectable_rows || !row->dressable || row->costume >= block_count)
			return {};
		const auto* block = blocks.data() + row->costume * block_size;
		look out{selected};
		for (u32 part = 0; part < item_slots; ++part)
			out.items[part] = bytes::be16(block + equipped_offset + part * 2);
		for (u32 part = 0; part < colour_parts; ++part)
			out.colours[part] = static_cast<s8>(block[colour_offset + part]);
		return normalise(out);
	}

	std::optional<std::array<u8, blocks_size>> shop_blocks(const look& wanted) noexcept
	{
		const auto normal = normalise(wanted);
		const auto* table = pbd::custom_catalogue::current();
		const auto* selected = catalogue_row(wanted.row);
		if (!normal || !table || !selected || !selected->dressable)
			return {};
		std::array<u8, blocks_size> owned{};
		for (const auto& row : *table)
		{
			if (row.fighter != selected->fighter || !row.dressable || row.costume >= block_count)
				continue;
			auto* block = owned.data() + row.costume * block_size;
			u32 count = 0;
			for (u16 item = 1; item < 128; ++item)
				if (part_of(row, item))
				{
					if (count >= equipped_offset / 2)
						return {};
					bytes::put_be16(block + count * 2, item);
					++count;
				}
			for (u32 part = 0; part < colour_parts; ++part)
			{
				if (row.colours[part] > 32)
					return {};
				const u32 mask = row.colours[part] == 32 ? ~u32{0} : (u32{1} << row.colours[part]) - 1;
				bytes::put_be32(block + 0x48 + part * 4, mask);
			}
		}
		return record_blocks(owned, *normal);
	}
} // namespace pbd::custom_look
