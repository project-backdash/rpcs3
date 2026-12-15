#pragma once

#include "Crypto/sha256.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string_view>

// Code identity by digest: the SHA-256 of named guest words, read big-endian in order, must equal the expected digest.
namespace pbd::code_digest
{
	using digest = std::array<std::uint8_t, 32>;
	// Never publish a digest over fewer than four instructions.
	inline constexpr std::size_t min_words = 4;
	inline constexpr std::size_t max_words = 64;

	// Not defined: parse() calls it on malformed text, which makes that call no constant expression and so a compile error.
	void malformed_digest_text();

	// The digest a 64-digit lowercase hex string spells, at compile time; a malformed string does not compile.
	consteval digest parse(std::string_view hex)
	{
		const auto nibble = [](char c) -> std::uint8_t
		{
			if (c >= '0' && c <= '9')
				return static_cast<std::uint8_t>(c - '0');
			if (c < 'a' || c > 'f')
				malformed_digest_text();
			return static_cast<std::uint8_t>(c - 'a' + 10);
		};
		if (hex.size() != 64)
			malformed_digest_text();
		digest out{};
		for (std::size_t i = 0; i < out.size(); ++i)
			out[i] = static_cast<std::uint8_t>(nibble(hex[2 * i]) << 4 | nibble(hex[2 * i + 1]));
		return out;
	}

	// The SHA-256 of `bytes`; all zero bytes if the hash could not be taken, which no check expects.
	inline digest of(std::span<const std::uint8_t> bytes) noexcept
	{
		digest out{};
		if (mbedtls_sha256_ret(bytes.data(), bytes.size(), out.data(), 0) != 0)
			out.fill(0);
		return out;
	}

	inline bool matches(std::span<const std::uint8_t> bytes, const digest& expected) noexcept
	{
		digest actual{};
		return mbedtls_sha256_ret(bytes.data(), bytes.size(), actual.data(), 0) == 0 && actual == expected;
	}

	inline void put_big_endian(std::uint8_t* out, std::uint32_t value) noexcept
	{
		out[0] = static_cast<std::uint8_t>(value >> 24);
		out[1] = static_cast<std::uint8_t>(value >> 16);
		out[2] = static_cast<std::uint8_t>(value >> 8);
		out[3] = static_cast<std::uint8_t>(value);
	}

	// Whether the words at `addresses`, read through `read(address, std::uint32_t& value) -> bool`, hash to `expected`.
	template <typename Read>
	bool words_match(std::span<const std::uint32_t> addresses, const digest& expected, Read&& read)
	{
		if (addresses.size() < min_words || addresses.size() > max_words)
			return false;
		std::array<std::uint8_t, 4 * max_words> bytes{};
		for (std::size_t i = 0; i < addresses.size(); ++i)
		{
			std::uint32_t value = 0;
			if (!read(addresses[i], value))
				return false;
			put_big_endian(bytes.data() + 4 * i, value);
		}
		return matches(std::span<const std::uint8_t>(bytes.data(), 4 * addresses.size()), expected);
	}
	template <typename Read>
	bool words_match(std::initializer_list<std::uint32_t> addresses, const digest& expected, Read&& read)
	{
		return words_match(std::span<const std::uint32_t>(addresses.begin(), addresses.size()), expected, read);
	}

	// A fixed check: its addresses and the digest of the words they must hold.
	template <std::size_t N>
	struct site
	{
		static_assert(N >= min_words && N <= max_words);
		std::array<std::uint32_t, N> addresses;
		digest sha256;
	};
	template <std::size_t N, typename Read>
	bool matches(const site<N>& code, Read&& read)
	{
		return words_match(std::span<const std::uint32_t>(code.addresses), code.sha256, read);
	}

	// Each thread remembers a verified span for a hot callback. Compare all words on every visit.
	template <std::size_t N>
	class remembered_word
	{
		static_assert(N >= min_words && N <= max_words);

	public:
		explicit constexpr remembered_word(const digest& expected) noexcept : m_expected(expected)
		{
		}
		bool matches(const std::array<std::uint32_t, N>& words) noexcept
		{
			if (m_verified)
				return words == m_matched;
			std::array<std::uint8_t, 4 * N> bytes{};
			for (std::size_t i = 0; i < N; ++i)
				put_big_endian(bytes.data() + 4 * i, words[i]);
			if (!code_digest::matches(bytes, m_expected))
				return false;
			m_matched = words;
			m_verified = true;
			return true;
		}

	private:
		digest m_expected;
		std::array<std::uint32_t, N> m_matched{};
		bool m_verified = false;
	};
} // namespace pbd::code_digest
