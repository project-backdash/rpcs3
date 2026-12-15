#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace pbd::json
{
	// Bytes as two lowercase hex digits each, the form the replay files give byte fields.
	inline std::string lower_hex(std::span<const std::uint8_t> bytes)
	{
		constexpr char digits[] = "0123456789abcdef";
		std::string out(2 * bytes.size(), '0');
		for (std::size_t at = 0; at < bytes.size(); ++at)
		{
			out[2 * at] = digits[bytes[at] >> 4];
			out[2 * at + 1] = digits[bytes[at] & 15];
		}
		return out;
	}
	namespace hex_detail
	{
		template <typename Char>
		constexpr int nibble(Char c) noexcept
		{
			return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
			                                                               -1;
		}
		template <typename Char>
		constexpr bool parse_lower_hex(std::basic_string_view<Char> text, std::span<std::uint8_t> out) noexcept
		{
			if (text.size() != 2 * out.size())
				return false;
			for (const Char c : text)
				if (nibble(c) < 0)
					return false;
			for (std::size_t at = 0; at < out.size(); ++at)
				out[at] = static_cast<std::uint8_t>(nibble(text[2 * at]) << 4 | nibble(text[2 * at + 1]));
			return true;
		}
	} // namespace hex_detail
	// Reads `out` back from exactly that form. Any other text, the same bytes in capitals included, is refused and
	// leaves `out` as it was, so a byte field has one spelling. The wide form reads an environment value on Windows.
	inline bool parse_lower_hex(std::string_view text, std::span<std::uint8_t> out) noexcept
	{
		return hex_detail::parse_lower_hex(text, out);
	}
	inline bool parse_lower_hex(std::wstring_view text, std::span<std::uint8_t> out) noexcept
	{
		return hex_detail::parse_lower_hex(text, out);
	}
	// The JSON string for text: quotes and backslashes are escaped, control bytes (below 0x20) become hex escapes, and
	// every other byte (DEL, '/', UTF-8) is copied as it is, so valid UTF-8 text stays valid.
	inline std::string quoted(std::string_view text)
	{
		std::string out = "\"";
		constexpr char digits[] = "0123456789abcdef";
		for (const char byte : text)
		{
			const auto c = static_cast<unsigned char>(byte);
			if (c == '"' || c == '\\')
			{
				out += '\\';
				out += static_cast<char>(c);
			}
			else if (c < 0x20)
			{
				out += "\\u00";
				out += digits[c >> 4];
				out += digits[c & 0xf];
			}
			else
				out += static_cast<char>(c);
		}
		out += '"';
		return out;
	}
	inline std::string nullable_quoted(const char* text)
	{
		return text ? quoted(text) : "null";
	}

	// One JSON object, written field by field in call order. An integer prints as fmt's %u or %d print a value of the
	// same type, and fixed() as printf's %.Nf, so a record keeps its bytes when it moves here from a format string.
	class object_writer
	{
	public:
		object_writer& boolean(std::string_view name, bool value)
		{
			key(name) += value ? "true" : "false";
			return *this;
		}
		template <typename T>
			requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
		object_writer& integer(std::string_view name, T value)
		{
			char digits[24];
			const auto end = std::to_chars(digits, digits + sizeof(digits), value).ptr;
			key(name).append(digits, end);
			return *this;
		}
		object_writer& string(std::string_view name, std::string_view text)
		{
			key(name) += quoted(text);
			return *this;
		}
		// Text that is already JSON: a nested object, an array, null.
		object_writer& value(std::string_view name, std::string_view json)
		{
			key(name) += json;
			return *this;
		}
		object_writer& fixed(std::string_view name, double value, int digits)
		{
			auto& out = key(name);
			const auto size = static_cast<std::size_t>(std::snprintf(nullptr, 0, "%.*f", digits, value));
			const auto at = out.size();
			out.resize(at + size + 1);
			std::snprintf(out.data() + at, size + 1, "%.*f", digits, value);
			out.resize(at + size);
			return *this;
		}
		std::string text() const
		{
			return m_text + '}';
		}
		// The object as one line of a JSON-lines file.
		std::string line() const
		{
			return m_text + "}\n";
		}

	private:
		std::string m_text = "{";
		std::string& key(std::string_view name)
		{
			if (m_text.size() > 1)
				m_text += ',';
			m_text += '"';
			m_text += name;
			m_text += "\":";
			return m_text;
		}
	};
} // namespace pbd::json
