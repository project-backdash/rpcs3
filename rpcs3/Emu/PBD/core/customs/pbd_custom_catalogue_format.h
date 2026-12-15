#pragma once

#include "Emu/PBD/core/game/pbd_code_digest.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// Per character row: fighter, costume, whether the costume takes a custom look, each part's wearable items and each
// colour list's length. A look stays inside its row's lists.
namespace pbd::custom_catalogue
{
	inline constexpr std::array<std::uint8_t, 8> magic{'P', 'B', 'D', 'C', 'C', '0', '0', '1'};
	inline constexpr std::size_t row_count = 86, header_size = 12, row_size = 67, pair_size = 4;
	inline constexpr std::size_t file_size = header_size + row_count * row_size;
	inline constexpr std::size_t pairs_size = row_count * pair_size;
	inline constexpr std::uint32_t pairs_address = 0x4403c0, pairs_stride = 0x24;
	inline constexpr auto file_digest = code_digest::parse("95d7a16ebef4cee0c1f1e94cc3fa527cd0f942b631b1afc177805ea5e94439fa");
	inline constexpr auto pairs_digest = code_digest::parse("34b821422881d895dca1f3a01313ccb10758bb0eb6b9e17582254d2a72c3e1d5");

	struct row
	{
		std::uint16_t fighter;
		std::uint8_t costume;
		bool dressable;
		std::array<std::array<std::uint64_t, 2>, 4> items;
		std::array<std::uint8_t, 3> colours;
		std::uint8_t aura_item = 0xff;
		bool operator==(const row&) const = default;
	};

	using table = std::array<row, row_count>;

	// The executable's load at each boot clears and installs the table; costume and online code read it on any thread.
	struct installation
	{
		std::atomic<const table*> table_pointer{};
	};
	namespace detail
	{
		inline installation installed;
	}

	inline const table* current() noexcept
	{
		return detail::installed.table_pointer.load(std::memory_order_acquire);
	}

	inline void clear() noexcept
	{
		detail::installed.table_pointer.store(nullptr, std::memory_order_release);
	}

	inline void install(const table& value) noexcept
	{
		const table* empty = nullptr;
		detail::installed.table_pointer.compare_exchange_strong(empty, &value, std::memory_order_release, std::memory_order_relaxed);
	}

	template <typename Word>
	constexpr Word read_word(const std::uint8_t* bytes) noexcept
	{
		Word value = 0;
		for (std::size_t i = 0; i < sizeof(Word); ++i)
			value = static_cast<Word>((value << 8) | bytes[i]);
		return value;
	}

	constexpr bool loader_dresses(std::uint16_t fighter, std::uint16_t costume) noexcept
	{
		return costume < 2 || (costume == 2 && (fighter == 7 || fighter == 24));
	}

	inline std::optional<table> parse(std::span<const std::uint8_t> file, std::span<const std::uint8_t> pairs) noexcept
	{
		if (file.size() != file_size || pairs.size() != pairs_size || read_word<std::uint32_t>(file.data() + magic.size()) != row_count)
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
			entry.fighter = read_word<std::uint16_t>(pair);
			const auto costume = read_word<std::uint16_t>(pair + 2);
			if (entry.fighter >= 35 || costume >= 5)
				return {};
			entry.costume = static_cast<std::uint8_t>(costume);
			for (auto& part : entry.items)
				for (auto& word : part)
				{
					word = read_word<std::uint64_t>(cursor);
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
