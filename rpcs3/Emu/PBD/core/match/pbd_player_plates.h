#pragma once

#include "Emu/PBD/core/match/pbd_set_manifest.h"

// Display-only friend profiles. Both peers compare the selected ranks and names at the existing scene barrier.
namespace pbd::player_plates
{
	struct document
	{
		std::array<set_channel::fighter, 2> players;
		std::vector<std::string> ignored;
	};

	struct plan
	{
		// Both plans borrow from the session's immutable friend document.
		std::array<std::string_view, 2> names;
		std::array<std::uint32_t, 2> ranks{};
		bool operator==(const plan&) const = default;
	};

	std::optional<document> parse(std::string_view text);
	plan selected(const document& profiles, const std::array<std::uint32_t, 2>& rows);

	// Capsules require nonempty labels. Unknown names retain the recording format's existing generic player names.
	std::array<std::string, 2> replay_names(const plan& value);
	std::uint32_t word(const plan& value);
	plan agreed(const plan& value, bool same);
} // namespace pbd::player_plates
