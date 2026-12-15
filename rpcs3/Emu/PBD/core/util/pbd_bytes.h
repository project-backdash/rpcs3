#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Byte order where PBD reads and writes raw bytes: the game's memory and saves are big-endian (the PS3's own order);
// PBD's peer messages and its spectator files are little-endian.
namespace pbd::bytes
{
	// The big-endian 32-bit word at `bytes`.
	constexpr std::uint32_t be32(const std::uint8_t* bytes) noexcept
	{
		return std::uint32_t{bytes[0]} << 24 | std::uint32_t{bytes[1]} << 16 | std::uint32_t{bytes[2]} << 8 | bytes[3];
	}

	// The little-endian 32-bit word at `bytes`.
	constexpr std::uint32_t le32(const std::uint8_t* bytes) noexcept
	{
		return std::uint32_t{bytes[0]} | std::uint32_t{bytes[1]} << 8 | std::uint32_t{bytes[2]} << 16 |
		       std::uint32_t{bytes[3]} << 24;
	}

	// The little-endian 64-bit word at `bytes`.
	constexpr std::uint64_t le64(const std::uint8_t* bytes) noexcept
	{
		return le32(bytes) | std::uint64_t{le32(bytes + 4)} << 32;
	}

	// The little-endian Value at `at` in `in`.
	template <typename Value>
	constexpr Value load(std::span<const std::uint8_t> in, std::size_t at) noexcept
	{
		Value value = 0;
		for (std::size_t i = 0; i < sizeof(Value); i++)
			value |= static_cast<Value>(Value{in[at + i]} << (8 * i));
		return value;
	}

	// Writes `value` little-endian at `at` in `out`.
	template <typename Value>
	constexpr void store(std::span<std::uint8_t> out, std::size_t at, Value value) noexcept
	{
		for (std::size_t i = 0; i < sizeof(Value); i++)
			out[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
	}
} // namespace pbd::bytes
