#include "Emu/PBD/core/practice/pbd_movement_recovery.h"

#include "Emu/PBD/core/practice/pbd_movement_sequence.h"

namespace pbd::practice::movement
{
	const char* settle_text(settle value) noexcept
	{
		return value == settle::actionable ? "actionable" : value == settle::unconfirmed ? "unconfirmed" :
		                                                value == settle::fallback        ? "fallback" :
		                                                value == settle::capped          ? "capped" :
		                                                value == settle::skipped         ? "skipped_backturned" :
		                                                                                   "waiting";
	}

	settle recovery_verdict(std::optional<bool> rest, std::uint32_t waited, bool moved) noexcept
	{
		if (waited >= settle_cap_frames)
			return settle::capped;
		if (!rest)
			return waited >= settle_fallback_frames ? settle::fallback : settle::waiting;
		if (!*rest || waited < recovery_min_frames)
			return settle::waiting;
		// Back at rest. An action that never showed a move (its inputs did nothing, or the reading does not follow moves)
		// cannot prove its recovery is over, so the fixed wait applies.
		return moved ? settle::actionable : waited >= settle_fallback_frames ? settle::unconfirmed :
		                                                                       settle::waiting;
	}

	settle ready_verdict(std::optional<bool> rest, std::uint32_t waited, std::uint32_t neutral) noexcept
	{
		if (waited >= settle_cap_frames)
			return settle::capped;
		if (!rest)
			return neutral >= ready_fallback_neutral_frames ? settle::fallback : settle::waiting;
		return *rest && neutral >= action_lead_neutral_frames ? settle::actionable : settle::waiting;
	}

	const char* facing_text(facing value) noexcept
	{
		return value == facing::toward ? "toward" : value == facing::turned ? "turned" :
		                                        value == facing::backturned ? "backturned" :
		                                                                      "unknown";
	}

	float facing16_yaw(std::int16_t value) noexcept
	{
		return static_cast<float>(value) * (std::numbers::pi_v<float> / 32768.f);
	}

	std::optional<float> facing_error_degrees(float yaw, float x, float z, float opponent_x, float opponent_z) noexcept
	{
		const float dx = opponent_x - x, dz = opponent_z - z;
		if (!std::isfinite(yaw) || !std::isfinite(dx) || !std::isfinite(dz) || std::hypot(dx, dz) < 1.f)
			return std::nullopt;
		const float off = std::remainder(std::atan2(dx, dz) - yaw, 2.f * std::numbers::pi_v<float>);
		return std::abs(off) * (180.f / std::numbers::pi_v<float>);
	}

	facing facing_verdict(std::optional<float> error_degrees) noexcept
	{
		if (!error_degrees || !std::isfinite(*error_degrees))
			return facing::unknown;
		return *error_degrees <= facing_limit_degrees ? facing::toward : *error_degrees >= backturned_degrees ? facing::backturned :
		                                                                                                        facing::turned;
	}

	bool faces_away(facing value) noexcept
	{
		return value == facing::turned || value == facing::backturned;
	}

	settle with_facing(settle verdict, facing value, std::uint32_t waited) noexcept
	{
		if (verdict == settle::waiting || !faces_away(value))
			return verdict;
		if (verdict == settle::capped || waited >= settle_cap_frames)
			return value == facing::backturned ? settle::skipped : settle::capped;
		return settle::waiting;
	}

	std::uint16_t turn_around::next() noexcept
	{
		const std::uint32_t at = frames % turn_cycle_frames;
		++frames;
		return at < turn_tap_frames ? forward : std::uint16_t{0};
	}

	bool may_flow(const input_sequence& movement, bool action_follows, facing now, bool unread_hit) noexcept
	{
		return movement.flow_at && action_follows && !faces_away(now) && !unread_hit;
	}
} // namespace pbd::practice::movement
