#include "Emu/PBD/core/game/pbd_function_hook_config.h"

#include <charconv>

namespace pbd::fn_hook
{
	address_parse_result parse_hook_addresses(std::string_view name, std::string_view text)
	{
		address_parse_result result;
		constexpr std::string_view separators = ",; \t\r\n";
		for (std::size_t pos = text.find_first_not_of(separators); pos != text.npos;)
		{
			const auto end = text.find_first_of(separators, pos);
			const auto token = text.substr(pos, end == text.npos ? end : end - pos);
			std::uint32_t value = 0;
			std::string reason;
			if (!token.starts_with("0x") || token.size() <= 2)
				reason = "requires 0x followed by hexadecimal digits";
			else
			{
				const auto parsed = std::from_chars(token.data() + 2, token.data() + token.size(), value, 16);
				if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size())
					reason = "not a complete 32-bit hexadecimal address";
				else if (value & 3)
					reason = "not 4-byte aligned";
			}
			if (reason.empty())
				result.values.push_back(value);
			else
				result.errors.push_back(std::string(name) + " token '" + std::string(token) + "': " + reason);
			pos = end == text.npos ? end : text.find_first_not_of(separators, end);
		}
		return result;
	}
} // namespace pbd::fn_hook
