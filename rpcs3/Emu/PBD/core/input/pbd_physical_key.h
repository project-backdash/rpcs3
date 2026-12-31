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

	inline constexpr struct scan_pair
	{
		unsigned position;
		unsigned scan;
	} windows_codes[] = {{89, 0x73}, {124, 0x7d}};

	inline unsigned windows_scan(unsigned position)
	{
		for (const auto& code : windows_codes)
			if (code.position == position)
				return code.scan;
		return position;
	}
	inline unsigned windows_position(unsigned scan)
	{
		for (const auto& code : windows_codes)
			if (code.scan == scan)
				return code.position;
		return scan;
	}
} // namespace pbd::physical_key
