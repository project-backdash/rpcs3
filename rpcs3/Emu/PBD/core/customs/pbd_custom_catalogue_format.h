#pragma once

#include "Emu/PBD/core/game/pbd_code_digest.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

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
	inline constexpr std::uint32_t pairs_address = game_address::character_rows, pairs_stride = game_address::character_row_stride;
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

	// Readers keep the pointer until exit. Only install a table with static storage.
	void install(const table&&) = delete;
	inline void install(const table& value) noexcept
	{
		const table* empty = nullptr;
		detail::installed.table_pointer.compare_exchange_strong(empty, &value, std::memory_order_release, std::memory_order_relaxed);
	}

	constexpr bool loader_dresses(std::uint16_t fighter, std::uint16_t costume) noexcept
	{
		return costume < 2 || (costume == 2 && (fighter == 7 || fighter == 24));
	}

	std::optional<table> parse(std::span<const std::uint8_t> file, std::span<const std::uint8_t> pairs) noexcept;
} // namespace pbd::custom_catalogue
