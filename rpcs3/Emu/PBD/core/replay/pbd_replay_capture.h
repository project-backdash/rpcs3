#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

// Replay rewind memory: the static pages of the checkpoint memory map plus the write-fault journal.
namespace pbd::replay_capture
{
	inline constexpr std::string_view undo_deny_module = "cellGcm_Library";

	inline std::vector<std::uint32_t> static_checkpoint_pages()
	{
		std::vector<std::uint32_t> result;
		result.reserve(616);
		for (const auto& [begin, end] : game_address::static_ranges)
			for (auto page = begin; page < end; page += 4096)
				result.push_back(page);
		return result;
	}

	template <typename Find>
	bool requested(Find&& find) noexcept
	{
		const auto is = [&](const char* key, std::string_view expected)
		{
			const auto* value = find(key);
			return value && std::string_view(value) == expected;
		};
		return is("PBD_REPLAY_CONTROLS", "1") &&
		       (is("PBD_REPLAY_TAKEOVER", "fast") ||
				   ((is("PBD_REPLAY_TAKEOVER", "1") || is("PBD_REPLAY_TAKEOVER", "relaunch")) &&
					   is("PBD_REPLAY_TAKEOVER_FAST", "1")));
	}
} // namespace pbd::replay_capture
