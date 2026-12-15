#pragma once

#include <charconv>
#include <string_view>

namespace pbd::physical_key
{
	inline constexpr bool supported(unsigned position)
	{
		return (position >= 2 && position <= 13) || (position >= 16 && position <= 27) ||
		       (position >= 30 && position <= 41) || (position >= 43 && position <= 53) ||
		       position == 86 || position == 89 || position == 124;
	}

	// A saved scan is a Linux input key number. The optional suffix names the glyph shown when it was bound.
	inline unsigned scan(std::string_view binding)
	{
		if (!binding.starts_with("Scan:"))
			return 0;
		binding.remove_prefix(5);
		const auto number = binding.substr(0, binding.find(':'));
		unsigned value = 0;
		const auto end = number.data() + number.size();
		const auto parsed = std::from_chars(number.data(), end, value);
		return parsed.ec == std::errc{} && parsed.ptr == end && supported(value) ? value : 0;
	}

	inline unsigned windows_scan(unsigned scan)
	{
		switch (scan)
		{
		case 89: return 0x73;
		case 124: return 0x7d;
		default: return scan;
		}
	}

	inline unsigned windows_position(unsigned scan)
	{
		switch (scan)
		{
		case 0x73: return 89;
		case 0x7d: return 124;
		default: return scan;
		}
	}
} // namespace pbd::physical_key
