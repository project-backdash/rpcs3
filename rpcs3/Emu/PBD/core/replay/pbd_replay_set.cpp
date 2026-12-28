#include "Emu/PBD/core/replay/pbd_replay_set.h"

#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::replay_set
{
	std::optional<score> parse(std::string_view text, std::string_view replay)
	{
		using namespace pbd::json;
		if (text.empty() || text.size() > 512)
			return std::nullopt;
		const auto parsed = json_parser(text, 16, 512).parse();
		if (!parsed.value || parsed.value->kind != json_kind::object || parsed.value->fields.size() != (replay.empty() ? 4u : 5u) ||
			!is(parsed.value->find("schema"), schema))
			return std::nullopt;
		if (!replay.empty())
		{
			const auto* digest = parsed.value->find("replaySha256");
			if (!digest || digest->kind != json_kind::string || digest->text != replay || !is_sha256(digest->text))
				return std::nullopt;
		}
		score out;
		if (!number32(parsed.value->find("firstTo"), 0, max_first_to, out.first_to))
			return std::nullopt;
		const auto limit = out.first_to ? out.first_to : max_first_to;
		if (!number32(parsed.value->find("left"), 0, limit - 1, out.left) ||
			!number32(parsed.value->find("right"), 0, limit - 1, out.right))
			return std::nullopt;
		return out;
	}
} // namespace pbd::replay_set
