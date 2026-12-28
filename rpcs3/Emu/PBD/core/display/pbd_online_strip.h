#pragma once

#include <algorithm>
#include <array>
#include <string_view>

// When the list of players to challenge shows over Practice: "Challenge list" in the menu. The names are the ones the
// launcher saves in its settings and sends to the game window; the labels are what the menu shows.
namespace pbd::online_strip
{
	struct choice
	{
		std::string_view name, label;
	};
	inline constexpr std::array<choice, 5> choices{{{"always", "Always show"}, {"fade-3", "Fade after 3 seconds"},
		{"fade-5", "Fade after 5 seconds"}, {"fade-10", "Fade after 10 seconds"}, {"hide", "Hide"}}};
	inline constexpr std::string_view default_choice = "fade-5";

	constexpr bool known(std::string_view name)
	{
		return std::any_of(choices.begin(), choices.end(), [name](const choice& c)
			{
				return c.name == name;
			});
	}
} // namespace pbd::online_strip
