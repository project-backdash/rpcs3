#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>

namespace pbd
{
	// FNV-1a, the small hash behind every word that two PCs compare to agree on a start, a segment or what a screen shows,
	// and behind the digests that records and file names carry. It finds honest differences and protects against nobody.
	// Another step or start value would refuse two builds that agree on everything else. core/ builds without upstream's
	// headers, so it cannot use the 64-bit step in util/fnv_hash.hpp.
	template <typename Word, Word start, Word prime>
	class fnv1a
	{
		Word m_value = start;

	public:
		constexpr fnv1a() = default;
		// Goes on from the value of another digest.
		constexpr explicit fnv1a(Word value) noexcept : m_value(value) {}

		constexpr void add_byte(std::uint8_t byte) noexcept
		{
			add_word(byte);
		}
		constexpr void add_bytes(std::span<const std::uint8_t> bytes) noexcept
		{
			for (const std::uint8_t byte : bytes)
				add_byte(byte);
		}
		// The bytes of `value`, the lowest first.
		template <std::unsigned_integral Value>
		constexpr void add_little_endian(Value value) noexcept
		{
			for (std::size_t at = 0; at < sizeof(Value); ++at)
				add_byte(static_cast<std::uint8_t>(value >> (8 * at)));
		}
		// One step for the whole word, which is another value than its bytes give.
		constexpr void add_word(Word word) noexcept
		{
			m_value = (m_value ^ word) * prime;
		}
		constexpr Word value() const noexcept
		{
			return m_value;
		}
	};
	using fnv1a32 = fnv1a<std::uint32_t, 0x811c9dc5u, 0x01000193u>;
	using fnv1a64 = fnv1a<std::uint64_t, 0xcbf29ce484222325ull, 0x100000001b3ull>;
} // namespace pbd
