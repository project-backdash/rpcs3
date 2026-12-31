#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>

namespace pbd::stage_names
{
	// The game's number of each stage and its display name, in the order of the numbers. The launcher's stage-names-v1.json
	// has the same names, so the game and the lobby show the same one: change both together. The asset test checks the versioned copy in tools/testdata.
	inline constexpr std::array<std::pair<std::uint32_t, std::string_view>, 34> names{{
		{0, "Dragon's Nest"},
		{1, "Burning Temple"},
		{2, "Waterfall"},
		{3, "Urban Jungle"},
		{4, "City at Sunset"},
		{5, "Moonlit Wilderness"},
		{6, "Pirate's Cove"},
		{7, "Secret Garden"},
		{8, "Cathedral"},
		{9, "Acid Rain"},
		{10, "Polar Paradise"},
		{11, "Hell's Gate"},
		{12, "Final Frontier"},
		{13, "Poolside"},
		{15, "Final Stage"},
		{17, "Western Gate"},
		{18, "Autumn Temple"},
		{19, "Meteor Shower"},
		{20, "Ghetto Pit"},
		{21, "City Lights"},
		{22, "Great Plains"},
		{23, "Galleon"},
		{24, "All Hollow's Eve"},
		{25, "Winter Palace"},
		{26, "Festival"},
		{27, "Aurora Australis"},
		{28, "Heaven's Gate"},
		{29, "Space Colony"},
		{30, "Pool Party"},
		{31, "Playroom"},
		{32, "Wolves' Den"},
		{33, "Industrial Complex"},
		{34, "Ominous Mist"},
		{37, "Inferno"},
	}};

	// The display name of a native stage id, or empty for an id the launcher does not name.
	inline constexpr std::string_view name(std::uint32_t id)
	{
		for (const auto& entry : names)
			if (entry.first == id)
				return entry.second;
		return {};
	}
} // namespace pbd::stage_names
