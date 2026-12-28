#include "Emu/PBD/core/game/pbd_game_profile.h"

#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"

namespace pbd::game_profile
{
	std::array<u8, 8> encode_record(const record& value) noexcept
	{
		std::array<u8, 8> out{};
		bytes::put_be32(out.data(), shown(value.wins, 0));
		bytes::put_be32(out.data() + 4, shown(value.losses, 0));
		return out;
	}

	u32 records_word(const std::array<std::optional<record>, 2>& shown) noexcept
	{
		fnv1a32 digest;
		for (const auto& side : shown)
		{
			digest.add_byte(side ? 1 : 0);
			for (const u8 byte : encode_record(side.value_or(record{})))
				digest.add_byte(byte);
		}
		return digest.value();
	}

	u32 profiles_word(const std::array<std::optional<record>, 2>& displayed_records, const std::array<std::optional<u32>, 2>& ranks) noexcept
	{
		fnv1a32 digest(records_word(displayed_records));
		if (ranks[0] || ranks[1])
			for (const auto& rank : ranks)
			{
				digest.add_byte(rank ? 1 : 0);
				digest.add_byte(rank_byte(rank.value_or(0)));
			}
		return digest.value();
	}

	std::array<std::optional<u32>, 2> agreed_ranks(std::array<std::optional<u32>, 2> ranks, bool agreed) noexcept
	{
		if (!agreed)
			for (auto& rank : ranks)
				if (rank)
					rank = 0;
		return ranks;
	}

	std::array<u8, name_units * 2> encode_name(std::string_view text) noexcept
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
