#include "Emu/PBD/core/util/pbd_json.h"

#include <charconv>
#include <cmath>
#include <limits>

namespace pbd::json
{
	std::string lower_hex(std::span<const std::uint8_t> bytes)
	{
		std::string out(2 * bytes.size(), '0');
		for (std::size_t at = 0; at < bytes.size(); ++at)
		{
			out[2 * at] = lower_hex_digits[bytes[at] >> 4];
			out[2 * at + 1] = lower_hex_digits[bytes[at] & 15];
		}
		return out;
	}

	bool parse_lower_hex(std::string_view text, std::span<std::uint8_t> out) noexcept
	{
		return hex_detail::parse_lower_hex(text, out);
	}

	bool parse_lower_hex(std::wstring_view text, std::span<std::uint8_t> out) noexcept
	{
		return hex_detail::parse_lower_hex(text, out);
	}

	bool is_sha256(std::string_view text) noexcept
	{
		std::array<std::uint8_t, 32> ignored{};
		return parse_lower_hex(text, ignored);
	}

	std::string quoted(std::string_view text)
	{
		std::string out = "\"";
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
				out += lower_hex_digits[c >> 4];
				out += lower_hex_digits[c & 0xf];
			}
			else
				out += static_cast<char>(c);
		}
		out += '"';
		return out;
	}

	std::string nullable_quoted(const char* text)
	{
		return text ? quoted(text) : "null";
	}

	object_writer::object_writer()
	{
		// Most records fit in 256 bytes, so most are written without regrowing the text.
		m_text.reserve(256);
	}

	object_writer& object_writer::boolean(std::string_view name, bool value)
	{
		key(name) += value ? "true" : "false";
		return *this;
	}

	object_writer& object_writer::string(std::string_view name, std::string_view text)
	{
		key(name) += quoted(text);
		return *this;
	}

	object_writer& object_writer::null(std::string_view name)
	{
		key(name) += "null";
		return *this;
	}

	object_writer& object_writer::value(std::string_view name, std::string_view json)
	{
		key(name) += json;
		return *this;
	}

	object_writer& object_writer::fields(const object_writer& other)
	{
		if (other.m_text.size() > 1)
		{
			if (m_text.size() > 1)
				m_text += ',';
			m_text.append(other.m_text, 1);
		}
		return *this;
	}

	object_writer& object_writer::fixed(std::string_view name, double value, int digits)
	{
		if (!std::isfinite(value))
			return null(name);
		// Fixed notation needs room for a sign, the longest integer part, a decimal point and the requested fraction.
		auto& out = key(name);
		if (digits < 0)
			digits = 6;
		constexpr std::size_t whole = std::numeric_limits<double>::max_exponent10 + 3;
		char buffer[whole + 32];
		std::string extra;
		if (digits > 32)
			extra.resize(whole + static_cast<std::size_t>(digits));
		auto* first = extra.empty() ? buffer : extra.data();
		const auto size = extra.empty() ? sizeof(buffer) : extra.size();
		const auto result = std::to_chars(first, first + size, value, std::chars_format::fixed, digits);
		if (result.ec == std::errc{})
			out.append(first, result.ptr);
		else
			out += "null";
		return *this;
	}

	std::string& object_writer::key(std::string_view name)
	{
		if (m_text.size() > 1)
			m_text += ',';
		m_text += '"';
		m_text += name;
		m_text += "\":";
		return m_text;
	}
} // namespace pbd::json
