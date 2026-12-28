#pragma once

#include <string_view>

// Capabilities `rpcs3 --pbd-features` prints without booting, so the launcher checks them before sending commands, keys
// or fields an older emulator would refuse.
namespace pbd::features
{
	inline constexpr std::string_view answer =
		R"({"schema":"pbd-features-1","features":["rank-stakes-1","ranked-notices-1","opponent-results-1","character-ranks-1","watch-fast-forward-1","watch-turn-1","watch-turn-confirm-1","watch-view-1"]})";
} // namespace pbd::features
