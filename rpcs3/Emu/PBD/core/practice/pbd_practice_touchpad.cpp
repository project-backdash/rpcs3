#include "Emu/PBD/core/practice/pbd_practice_touchpad.h"

#include <algorithm>

namespace pbd::practice::controls
{
	touchpad_mode parse_touchpad_mode(std::string_view text) noexcept
	{
		const auto is = [&](std::string_view word)
		{
			return text.size() == word.size() && std::equal(text.begin(), text.end(), word.begin(),
													 [](char a, char b)
													 {
														 return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
													 });
		};
		return is("start") ? touchpad_mode::start : is("select") ? touchpad_mode::select :
		                                                           touchpad_mode::split;
	}
} // namespace pbd::practice::controls
