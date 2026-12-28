#include "Emu/PBD/core/customs/pbd_catalogue_builder.h"

#include <algorithm>
#include <bit>
#include <string_view>

namespace pbd::custom_catalogue::builder
{
	namespace
	{
		struct item_record
		{
			word id;
			unsigned part;
			std::size_t size;
		};

		// The item record at `at`: a signature, the item's number, the part it dresses and the costumes that wear it, one
		// bit each. The signature also opens tables that are no item, whose fields are outside these limits.
		std::optional<item_record> item_at(view row, std::size_t at) noexcept
		{
			constexpr std::string_view signature{"PANTERA\0", 8};
			constexpr std::size_t shortest = 0x98;
			const std::size_t left = row.size() - at;
			if (left < shortest || !std::equal(signature.begin(), signature.end(), row.data() + at))
				return {};
			const word id = bytes::load<word>(row, at + 8), part = bytes::load<word>(row, at + 12), costumes = bytes::load<word>(row, at + 16);
			const std::size_t size = shortest + 4 * static_cast<std::size_t>(std::popcount(costumes));
			if (!id || id >= 128 || !std::has_single_bit(part) || part > 8 || !costumes || costumes > 7 || size > left)
				return {};
			return item_record{id, static_cast<unsigned>(std::countr_zero(part)), size};
		}

		struct colour_record
		{
			std::array<byte, 3> counts;
			std::size_t size;
		};

		// The colour record at `at`: its version, then three lists, each with its length and that many 36-byte entries.
		std::optional<colour_record> colours_at(view row, std::size_t at) noexcept
		{
			if (row[at] != 3)
				return {};
			colour_record record{};
			std::size_t end = at + 4;
			for (byte& length : record.counts)
			{
				if (end + 8 > row.size())
					return {};
				const word count = bytes::load<word>(row, end + 4);
				if (!count || count > 32)
					return {};
				length = static_cast<byte>(count);
				end += 8 + 36 * std::size_t{count};
			}
			if (end > row.size())
				return {};
			record.size = end - at;
			return record;
		}

		// Writes one row's items and colour counts to its place in the file. False when its records contradict each other.
		bool collect(view row, byte* out) noexcept
		{
			std::array<bool, 128> seen{};
			bool dressed = false, coloured = false;
			for (std::size_t at = 0; at + 4 <= row.size();)
			{
				if (const auto item = item_at(row, at))
				{
					if (seen[item->id])
						return false;
					seen[item->id] = dressed = true;
					// The file holds two big-endian 64-bit words per part.
					out[16 * item->part + 8 * (item->id / 64) + 7 - (item->id % 64) / 8] |= static_cast<byte>(1u << (item->id % 8));
					at += item->size;
				}
				else if (const auto colours = colours_at(row, at))
				{
					if (coloured)
						return false;
					coloured = true;
					std::copy(colours->counts.begin(), colours->counts.end(), out + 64);
					at += colours->size;
				}
				else
					at += 4;
			}
			return coloured || !dressed;
		}
	} // namespace

	std::optional<result> build(view pack) noexcept
	{
		if (pack.size() < directory_size || bytes::load<word>(pack, 0) != row_count)
			return {};
		result file{};
		std::copy(magic.begin(), magic.end(), file.begin());
		bytes::put_be32(file.data() + magic.size(), row_count);
		for (std::size_t i = 0; i < row_count; ++i)
		{
			const std::size_t offset = bytes::load<word>(pack, 4 + 8 * i), size = bytes::load<word>(pack, 8 + 8 * i);
			if (offset < directory_size || offset > pack.size() || size > pack.size() - offset ||
				!collect(pack.subspan(offset, size), file.data() + header_size + row_size * i))
				return {};
		}
		return file;
	}
} // namespace pbd::custom_catalogue::builder
