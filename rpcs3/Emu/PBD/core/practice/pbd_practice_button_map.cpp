#include "Emu/PBD/core/practice/pbd_practice_button_map.h"

#include <charconv>
#include <system_error>

namespace pbd::practice::controls
{
	bool parse_mapping(std::string_view text, button_map& out)
	{
		button_map parsed{};
		std::size_t count = 0;
		for (bool more = true; more; ++count)
		{
			if (count == parsed.size())
				return false;
			const auto end = text.find(',');
			const auto part = text.substr(0, end);
			unsigned value = 0;
			const auto [tail, ec] = std::from_chars(part.data(), part.data() + part.size(), value);
			// A slot may contain any combination of the four attacks, or off.
			if (part.empty() || ec != std::errc{} || tail != part.data() + part.size() || (value & ~unsigned{pad_bits::face}))
				return false;
			parsed[count] = static_cast<std::uint16_t>(value);
			more = end != std::string_view::npos;
			if (more)
				text.remove_prefix(end + 1);
		}
		if (count != 8 && count != parsed.size())
			return false;
		out = parsed;
		return true;
	}
} // namespace pbd::practice::controls
