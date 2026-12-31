#include "Emu/PBD/core/replay/pbd_replay_rewind.h"

#include <limits>

namespace pbd::replay_rewind
{
	bool journal_coverage::include(std::span<const u32> pages)
	{
		bool needed = false;
		for (const u32 page : pages)
			needed = seen.insert(page).second || needed;
		return needed;
	}

	std::optional<std::size_t> restore_choice(std::span<const point> points, u32 match, u32 frame, bool exact, u32 round) noexcept
	{
		std::optional<std::size_t> best, first;
		for (std::size_t i = 0; i < points.size(); ++i)
		{
			if (points[i].match != match)
				continue;
			if (!first)
				first = i;
			if (points[i].frame <= last_checkpoint_frame(frame))
				best = i;
		}
		if (!exact && round && (!frame || !best))
			if (const auto pinned = round_choice(points, match, round))
				return pinned;
		return best || exact ? best : first;
	}

	std::optional<std::size_t> round_choice(std::span<const point> points, u32 match, u32 round) noexcept
	{
		for (std::size_t i = 0; i < points.size(); ++i)
			if (points[i].match == match && points[i].round == round && points[i].pinned)
				return i;
		return std::nullopt;
	}

	std::optional<std::size_t> eviction_choice(std::span<const point> points, u64 total, u64 budget) noexcept
	{
		if (total <= budget || points.size() < 3)
			return std::nullopt;
		for (const bool pinned : {false, true})
		{
			std::optional<std::size_t> best;
			u32 best_span = std::numeric_limits<u32>::max();
			for (std::size_t i = 1; i + 1 < points.size(); ++i)
			{
				if (points[i].pinned != pinned || points[i].packing || points[i - 1].packing)
					continue;
				const u32 span = points[i + 1].index - points[i - 1].index;
				if (span < best_span)
				{
					best_span = span;
					best = i;
				}
			}
			if (best)
				return best;
		}
		return std::nullopt;
	}

	u16 repeat::poll(u16 held, u16 pressed, u16 buttons, u64 now_ms) noexcept
	{
		const u32 fresh = pressed & buttons;
		if (fresh)
		{
			button = static_cast<u16>(fresh & (~fresh + 1u));
			next_ms = now_ms ? now_ms + repeat_delay_ms : 0;
			return button;
		}
		if (!button || (held & buttons) != button)
		{
			button = 0;
			return 0;
		}
		if (!now_ms || !next_ms || now_ms < next_ms)
			return 0;
		next_ms = now_ms + repeat_interval_ms;
		return button;
	}

	void repeat::clear() noexcept
	{
		button = 0;
		next_ms = 0;
	}
} // namespace pbd::replay_rewind
