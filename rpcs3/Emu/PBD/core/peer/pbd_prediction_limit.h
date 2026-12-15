#pragma once

#include <algorithm>
#include <cstdint>

// Use a shallower prediction limit when a sustained lead shows the other PC is slower.
// See docs/design/session-boundaries.md.
namespace pbd::prediction_limit
{
	// A smoothed lead above this many frames counts towards a sustained lead.
	inline constexpr double sustained_lead = 2.0;
	// While waiting nearer, a wait only keeps the nearer limit when this peer is still at least this far ahead: a
	// wait at a level lead is the link's own depth, not the other PC's speed.
	inline constexpr double kept_lead = 1.0;
	// Boundaries a lead must last before the peer waits nearer, and boundaries without a wait that keeps the nearer
	// limit before it predicts to the session's bound again.
	inline constexpr std::uint32_t enter_after = 60, leave_after = 120;

	struct state
	{
		std::uint32_t leading = 0; // consecutive boundaries with a sustained lead, while predicting to the bound
		std::uint32_t free = 0;    // consecutive boundaries without a wait that keeps the nearer limit
		bool nearer = false;
	};

	// The nearer limit: two frames past what the transport delay and the link's one-way transit (`link`, in frames,
	// rounded up) need, never below three, never above the bound. On a link slow enough it is the bound itself.
	constexpr std::uint32_t near_limit(std::uint32_t delay, std::uint32_t link, std::uint32_t bound) noexcept
	{
		return std::min(bound, std::max<std::uint32_t>({delay + 2, link + 2, 3}));
	}

	// One step per boundary, before its wait. Returns the prediction limit for this boundary.
	constexpr std::uint32_t step(state& s, bool lead_valid, double lead, bool waited, std::uint32_t delay, std::uint32_t link,
		std::uint32_t bound) noexcept
	{
		if (s.nearer)
		{
			s.free = waited && lead_valid && lead >= kept_lead ? 0 : s.free + 1;
			if (s.free >= leave_after)
				s = {};
		}
		else
		{
			s.leading = lead_valid && lead > sustained_lead ? s.leading + 1 : 0;
			if (s.leading >= enter_after)
				s = {0, 0, true};
		}
		return s.nearer ? near_limit(delay, link, bound) : bound;
	}
} // namespace pbd::prediction_limit
