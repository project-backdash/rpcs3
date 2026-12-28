#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Writes and reads base64 without padding. Each byte sequence has one accepted text, so two texts differ whenever their bytes do.
namespace pbd::base64
{
	// The two characters after the letters and digits.
	enum class alphabet
	{
		standard, // + and /
		url       // - and _
	};

	// The value of one character, or -1 outside the alphabet.
	constexpr int digit(char character, alphabet letters) noexcept
	{
		if (character >= 'A' && character <= 'Z')
			return character - 'A';
		if (character >= 'a' && character <= 'z')
			return character - 'a' + 26;
		if (character >= '0' && character <= '9')
			return character - '0' + 52;
		if (character == (letters == alphabet::url ? '-' : '+'))
			return 62;
		if (character == (letters == alphabet::url ? '_' : '/'))
			return 63;
		return -1;
	}

	// Hands every byte of `text` to `put`. False for another character, a length that no bytes give, or unused bits that
	// are not zero; some bytes may have been handed over by then.
	template <class Put>
	constexpr bool read(std::string_view text, alphabet letters, Put&& put)
	{
		std::uint32_t bits = 0, count = 0;
		for (const char character : text)
		{
			const int value = digit(character, letters);
			if (value < 0)
				return false;
			bits = (bits << 6) | static_cast<std::uint32_t>(value);
			count += 6;
			if (count >= 8)
			{
				count -= 8;
				put(static_cast<std::uint8_t>(bits >> count));
			}
		}
		return count < 6 && !(bits & ((1u << count) - 1u));
	}

	inline std::optional<std::vector<std::uint8_t>> decode(std::string_view text, alphabet letters)
	{
		std::vector<std::uint8_t> out;
		out.reserve(text.size() / 4 * 3 + 2);
		if (!read(text, letters, [&](std::uint8_t byte)
				{
					out.push_back(byte);
				}))
			return std::nullopt;
		return out;
	}

	inline std::string encode(std::span<const std::uint8_t> bytes, alphabet letters)
	{
		const std::string_view digits = letters == alphabet::url ?
		                                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_" :
		                                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		std::string text;
		text.reserve((bytes.size() * 8 + 5) / 6);
		std::uint32_t bits = 0, count = 0;
		for (const std::uint8_t byte : bytes)
		{
			bits = (bits << 8) | byte;
			for (count += 8; count >= 6; count -= 6)
				text += digits[(bits >> (count - 6)) & 63];
		}
		if (count)
			text += digits[(bits << (6 - count)) & 63];
		return text;
	}
} // namespace pbd::base64
