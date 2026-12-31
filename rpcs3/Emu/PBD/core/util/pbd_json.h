#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace pbd::json
{
	inline constexpr char lower_hex_digits[] = "0123456789abcdef";
	// Bytes as two lowercase hex digits each, the form the replay files give byte fields.
	std::string lower_hex(std::span<const std::uint8_t> bytes);
	// An unsigned number as two such digits for each byte of its type, the highest first.
	template <typename T>
		requires(std::is_unsigned_v<T> && !std::is_same_v<T, bool>)
	constexpr std::array<char, 2 * sizeof(T)> fixed_hex(T value) noexcept
	{
		std::array<char, 2 * sizeof(T)> out{};
		for (std::size_t at = out.size(); at; value = static_cast<T>(value >> 4))
			out[--at] = lower_hex_digits[value & 15];
		return out;
	}
	// The value of one hex digit in either case, or -1.
	template <typename Char>
	constexpr int hex_digit(Char c) noexcept
	{
		return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
		                                    c >= 'A' && c <= 'F'     ? c - 'A' + 10 :
		                                                               -1;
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
	bool parse_lower_hex(std::string_view text, std::span<std::uint8_t> out) noexcept;
	bool parse_lower_hex(std::wstring_view text, std::span<std::uint8_t> out) noexcept;
	// Whether text spells a SHA-256 in that form.
	bool is_sha256(std::string_view text) noexcept;
	// The JSON string for text: quotes and backslashes are escaped, control bytes (below 0x20) become hex escapes, and
	// every other byte (DEL, '/', UTF-8) is copied as it is, so valid UTF-8 text stays valid.
	std::string quoted(std::string_view text);
	std::string nullable_quoted(const char* text);

	// One JSON object, written field by field in call order. An integer prints as fmt's %u or %d print a value of the
	// same type, hex() as fmt's "%08x" prints a u32 and "%016x" a u64, and fixed() as printf's %.Nf, so a record keeps
	// its bytes when it moves here from a format string.
	class object_writer
	{
	public:
		object_writer();
		object_writer& boolean(std::string_view name, bool value);
		// A boolean, or null when there is none.
		object_writer& boolean(std::string_view name, std::optional<bool> value)
		{
			return value ? boolean(name, *value) : null(name);
		}
		template <typename T>
			requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
		object_writer& integer(std::string_view name, T value)
		{
			append_integer(key(name), value);
			return *this;
		}
		// An integer, or null when there is none.
		template <typename T>
			requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
		object_writer& integer(std::string_view name, std::optional<T> value)
		{
			return value ? integer(name, *value) : null(name);
		}
		template <typename Range>
		object_writer& integer_array(std::string_view name, const Range& values)
		{
			auto& out = key(name) += '[';
			for (const auto value : values)
			{
				if (out.back() != '[')
					out += ',';
				append_integer(out, value);
			}
			out += ']';
			return *this;
		}
		// An unsigned integer as a quoted string of lowercase hex digits, two for each byte of its type.
		template <typename T>
			requires(std::is_unsigned_v<T> && !std::is_same_v<T, bool>)
		object_writer& hex(std::string_view name, T value)
		{
			append_hex(key(name), value);
			return *this;
		}
		template <typename Range>
		object_writer& hex_array(std::string_view name, const Range& values)
		{
			auto& out = key(name) += '[';
			for (const auto value : values)
			{
				if (out.back() != '[')
					out += ',';
				append_hex(out, value);
			}
			out += ']';
			return *this;
		}
		object_writer& string(std::string_view name, std::string_view text);
		object_writer& null(std::string_view name);
		// Insert a complete JSON value verbatim. Use string() for unquoted text that needs escaping.
		object_writer& value(std::string_view name, std::string_view json);
		// Every field of another object, after the ones written so far, so records can share a group of fields.
		object_writer& fields(const object_writer& other);
		// Uses a decimal point in every locale. Nonfinite measurements are missing (null).
		object_writer& fixed(std::string_view name, double value, int digits);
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
		std::string& key(std::string_view name);
		template <typename T>
			requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
		static void append_integer(std::string& out, T value)
		{
			char digits[24];
			out.append(digits, std::to_chars(digits, digits + sizeof(digits), value).ptr);
		}
		template <typename T>
			requires(std::is_unsigned_v<T> && !std::is_same_v<T, bool>)
		static void append_hex(std::string& out, T value)
		{
			const auto digits = fixed_hex(value);
			out += '"';
			out.append(digits.data(), digits.size());
			out += '"';
		}
	};
} // namespace pbd::json
