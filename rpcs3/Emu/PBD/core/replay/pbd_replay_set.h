#pragma once

#include "Emu/PBD/core/util/pbd_json_reader.h"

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
	inline std::optional<score> parse(std::string_view text, std::string_view replay = {})
	{
		using namespace pbd::json;
		if (text.empty() || text.size() > 512)
			return std::nullopt;
		const auto parsed = detail::json_parser(text, 16, 512).parse();
		if (!parsed.value || parsed.value->kind != json_kind::object || parsed.value->fields.size() != (replay.empty() ? 4u : 5u) ||
			!detail::is(parsed.value->find("schema"), schema))
			return std::nullopt;
		if (!replay.empty())
		{
			const auto* digest = parsed.value->find("replaySha256");
			if (!digest || digest->kind != json_kind::string || digest->text != replay || digest->text.size() != 64 ||
				digest->text.find_first_not_of("0123456789abcdef") != std::string_view::npos)
				return std::nullopt;
		}
		score out;
		if (!detail::number32(parsed.value->find("firstTo"), 0, max_first_to, out.first_to))
			return std::nullopt;
		const auto limit = out.first_to ? out.first_to : max_first_to;
		if (!detail::number32(parsed.value->find("left"), 0, limit - 1, out.left) ||
			!detail::number32(parsed.value->find("right"), 0, limit - 1, out.right))
			return std::nullopt;
		return out;
	}
} // namespace pbd::replay_set
