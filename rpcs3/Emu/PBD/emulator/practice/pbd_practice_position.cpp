#include "stdafx.h"
#include "pbd_practice_position.h"
#include "Emu/PBD/core/practice/pbd_practice_random.h"

#include <utility>

namespace pbd::practice
{
	using namespace pbd::game_lifecycle;

	std::array<pbd::game_lifecycle::actor_placement, 2> arranged(std::array<pbd::game_lifecycle::actor_placement, 2> pair,
		pbd::game_lifecycle::placement_variant variant) noexcept
	{
		if (variant.switched)
			std::swap(pair[0], pair[1]);
		if (!variant.dummy_back)
			return pair;
		const auto coordinate = [](s32 bits)
		{
			return std::bit_cast<float>(static_cast<u32>(bits));
		};
		auto& dummy = pair[1];
		const pbd::practice::walls::point at{coordinate(dummy.x), coordinate(dummy.z)};
		const pbd::practice::walls::point away{at.x - coordinate(pair[0].x), at.z - coordinate(pair[0].z)};
		if (std::isfinite(away.x) && std::isfinite(away.z) && std::hypot(away.x, away.z) >= 1.f)
		{
			const auto turned = facing_placement(at, away);
			dummy.facing = turned.facing;
			dummy.yaw_bits = turned.yaw_bits;
			return pair;
		}
		const float yaw = std::bit_cast<float>(dummy.yaw_bits);
		dummy.facing = std::bit_cast<s16>(static_cast<u16>(std::bit_cast<u16>(dummy.facing) + 0x8000u));
		dummy.yaw_bits = std::bit_cast<u32>(yaw > 0.f ? yaw - std::numbers::pi_v<float> : yaw + std::numbers::pi_v<float>);
		return pair;
	}

	std::optional<placement_token> random_destination(const pbd::practice::walls::boundary& arena,
		const practice_reset& command, std::array<u32, 2> actor_addresses, receipt* result)
	{
		const auto pair = pbd::practice::random_position(arena, command.random_seed,
			{750.f, 2000.f});
		if (!pair)
		{
			// The same seed and geometry will give the same refusal at every boundary.
			if (result)
			{
				result->reason = "random_position_unavailable";
				result->may_clear = false;
			}
			return {};
		}
		placement_token out;
		out.lifetime = command.lifetime;
		out.actors = actor_addresses;
		out.positions = {facing_placement(pair->actors[0], pair->forward),
			facing_placement(pair->actors[1], {-pair->forward.x, -pair->forward.z})};
		return out;
	}
} // namespace pbd::practice
