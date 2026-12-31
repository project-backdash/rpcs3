#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Callers validate the full field width at the requested offset before loading or storing.
// Byte order where PBD reads and writes raw bytes: the game's memory and saves are big-endian (the PS3's own order);
// PBD's peer messages and its spectator files are little-endian.
namespace pbd::bytes
{
	// The big-endian 16-bit word at `bytes`.
	constexpr std::uint16_t be16(const std::uint8_t* bytes) noexcept
	{
		return static_cast<std::uint16_t>(bytes[0] << 8 | bytes[1]);
	}

	// The big-endian 32-bit word at `bytes`.
	constexpr std::uint32_t be32(const std::uint8_t* bytes) noexcept
	{
		return std::uint32_t{bytes[0]} << 24 | std::uint32_t{bytes[1]} << 16 | std::uint32_t{bytes[2]} << 8 | bytes[3];
	}

	// The big-endian 64-bit word at `bytes`.
	constexpr std::uint64_t be64(const std::uint8_t* bytes) noexcept
	{
		return std::uint64_t{be32(bytes)} << 32 | be32(bytes + 4);
	}

	// Writes `value` big-endian at `out`.
	constexpr void put_be16(std::uint8_t* out, std::uint16_t value) noexcept
	{
		out[0] = static_cast<std::uint8_t>(value >> 8);
		out[1] = static_cast<std::uint8_t>(value);
	}

	// Writes `value` big-endian at `out`.
	constexpr void put_be32(std::uint8_t* out, std::uint32_t value) noexcept
	{
		put_be16(out, static_cast<std::uint16_t>(value >> 16));
		put_be16(out + 2, static_cast<std::uint16_t>(value));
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
