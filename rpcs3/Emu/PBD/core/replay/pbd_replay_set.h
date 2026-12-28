#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

// The set score going into a saved replay's game, for the score strip over the replay. The replay file holds one game and
// no set, and it never changes (its id is the digest of its bytes), so the launcher keeps the set beside it and hands the
// score to the game that plays it:
//   a game held ready reads replay-standby-set.json from its channel folder when it binds, written before the bind:
//     {"schema":"pbd-replay-set-1","replaySha256":"<the bound replay's digest>","firstTo":2,"left":1,"right":1}
//     The digest names the bound replay, so a file left over from another replay never applies;
//   a game started for one replay reads PBD_REPLAY_SET, the same object without replaySha256.
// Left and right follow the replay file's sides. Scores must be below the set length (1..10). Older entries with no
// known length use zero and scores 0..9. Anything else means no score and the strip shows the names alone.
namespace pbd::replay_set
{
	inline constexpr std::string_view schema = "pbd-replay-set-1";
	inline constexpr std::string_view file_name = "replay-standby-set.json";
	inline constexpr std::string_view environment_name = "PBD_REPLAY_SET";
	inline constexpr std::uint32_t max_first_to = 10;

	struct score
	{
		std::uint32_t first_to = 0, left = 0, right = 0;
		bool operator==(const score&) const = default;
	};

	// `replay`: the bound replay's SHA-256 for the held game's file, empty for the environment's object.
	std::optional<score> parse(std::string_view text, std::string_view replay = {});
} // namespace pbd::replay_set
