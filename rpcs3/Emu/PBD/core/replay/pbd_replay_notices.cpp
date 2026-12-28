#include "Emu/PBD/core/replay/pbd_replay_notices.h"

namespace pbd::replay_notices
{
	std::optional<placements> read(const json* value)
	{
		if (!value || value->kind != pbd::json::json_kind::array || value->items.size() != 2)
			return {};
		placements out;
		for (std::size_t side = 0; side < out.size(); ++side)
		{
			const auto& item = value->items[side];
			if (item.kind == pbd::json::json_kind::null)
				continue;
			out[side] = pbd::rank_stakes::read_placement(&item);
			if (!out[side] || item.fields.size() != 2)
				return {};
		}
		return out;
	}

	std::optional<json> capture(const pbd::set_notices::snapshot& shown, std::uint64_t generation)
	{
		if (!shown.active || shown.generation != generation || shown.mode != pbd::set_notices::set_mode::ranked)
			return {};
		std::vector<json> sides;
		for (const auto& player : shown.sides)
		{
			const auto& plate = player.shown;
			if (plate.shown == pbd::game_overlay::plate::kind::placing)
				sides.push_back(json::object({{"done", json::number(plate.done)}, {"total", json::number(plate.total)}}));
			else
				sides.emplace_back();
		}
		return json::array(std::move(sides));
	}

	pbd::set_notices::snapshot compose(const placements& recorded, std::uint32_t scene, std::uint32_t pending,
		bool first_intro, const std::array<bool, 2>& drawn, const std::array<bool, 2>& promoted,
		const std::array<std::uint32_t, 2>& stakes)
	{
		pbd::set_notices::set_view view;
		view.mode = pbd::set_notices::set_mode::ranked;
		view.placements = recorded;
		view.now = pbd::set_notices::screen_of(scene, pending);
		view.intro_side = pbd::set_notices::intro_side_of(scene, pending);
		view.first_intro = first_intro;
		view.plate_drawn = drawn;
		view.promoted = promoted;
		view.game_stakes = stakes;
		return pbd::set_notices::compose(view);
	}
} // namespace pbd::replay_notices
