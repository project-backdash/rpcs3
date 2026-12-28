#pragma once

#include "pbd_custom_catalogue_format.h"

#include <vector>

// Builds the catalogue from the costume pack that the game loads before VS character select. The pack opens with its row
// count and each row's offset and size. A row holds an item record for each item its costume can wear and, when the
// costume takes custom looks, one colour record. Every value is little-endian.
namespace pbd::custom_catalogue::builder
{
	using byte = std::uint8_t;
	using word = std::uint32_t;
	using view = std::span<const byte>;
	using result = std::array<byte, file_size>;

	inline constexpr std::size_t directory_size = 4 + 8 * row_count, largest_pack = 1024 * 1024;

	// Copies the pack from the game's memory; empty when the game has not loaded it. `read(address, out)` fills `out`
	// from guest memory and returns whether every byte was mapped.
	template <typename Read>
	std::vector<byte> loaded_pack(Read&& read)
	{
		const auto pointer = [&](word address) -> word
		{
			std::array<byte, 4> value{};
			return read(address, std::span<byte>{value}) ? bytes::be32(value.data()) : 0;
		};
		const word buffers = pointer(game_address::resource_buffers);
		const word address = buffers ? pointer(buffers + 4 * game_address::costume_pack_buffer) : 0;
		std::vector<byte> pack(directory_size);
		if (!address || !read(address, std::span<byte>{pack}) || bytes::load<word>(pack, 0) != row_count)
			return {};
		// The rows lie in order, so the last one ends the pack.
		const std::size_t size = std::size_t{bytes::load<word>(pack, directory_size - 8)} + bytes::load<word>(pack, directory_size - 4);
		if (size < directory_size || size > largest_pack)
			return {};
		pack.resize(size);
		if (!read(address, std::span<byte>{pack}))
			return {};
		return pack;
	}

	std::optional<result> build(view pack) noexcept;
} // namespace pbd::custom_catalogue::builder
