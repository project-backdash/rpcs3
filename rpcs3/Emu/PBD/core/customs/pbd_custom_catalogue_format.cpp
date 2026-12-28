#include "Emu/PBD/core/customs/pbd_custom_catalogue_format.h"

#include "Emu/PBD/core/util/pbd_bytes.h"

namespace pbd::custom_catalogue
{
	std::optional<table> parse(std::span<const std::uint8_t> file, std::span<const std::uint8_t> pairs) noexcept
	{
		if (file.size() != file_size || pairs.size() != pairs_size || bytes::be32(file.data() + magic.size()) != row_count)
			return {};
		for (std::size_t i = 0; i < magic.size(); ++i)
			if (file[i] != magic[i])
				return {};
		table result{};
		const auto* cursor = file.data() + header_size;
		for (std::size_t i = 0; i < row_count; ++i)
		{
			auto& entry = result[i];
			const auto* pair = pairs.data() + i * pair_size;
			entry.fighter = bytes::be16(pair);
			const auto costume = bytes::be16(pair + 2);
			if (entry.fighter >= supported_game::character_count || costume >= 5)
				return {};
			entry.costume = static_cast<std::uint8_t>(costume);
			for (auto& part : entry.items)
				for (auto& word : part)
				{
					word = bytes::be64(cursor);
					cursor += sizeof(word);
				}
			for (auto& count : entry.colours)
			{
				count = *cursor++;
				if (count > 32)
					return {};
			}
			entry.dressable = i < row_count - 1 && loader_dresses(entry.fighter, costume) && entry.colours[0] && entry.colours[1] && entry.colours[2];
		}
		return result;
	}
} // namespace pbd::custom_catalogue
