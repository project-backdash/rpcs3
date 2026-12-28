#pragma once

// Replay rewind: which in-memory checkpoints a watched replay keeps, restores and evicts. Each holds the static pages
// and an undo journal; removing one folds its journal into the one before, so every kept checkpoint still restores.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_set>

namespace pbd::replay_rewind
{
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	using s32 = std::int32_t;

	// One checkpoint per second of fight; each round's first fight boundary is always kept (pinned).
	inline constexpr u32 spacing = 60;
	// Rewind and fast forward move five seconds per press; a held press repeats.
	inline constexpr u32 step_frames = 300;
	inline constexpr u32 repeat_delay_ms = 400, repeat_interval_ms = 200;
	// The frame of the recorded fight that a boundary plays. The recording's first input runs at `anchor`; ~0u is before that.
	constexpr u32 recorded_frame(u32 boundary, u32 anchor, u32 first_battle_input) noexcept
	{
		if (anchor == ~0u || boundary < anchor)
			return 0;
		const u32 input = boundary - anchor;
		return input > first_battle_input ? input - first_battle_input : 0;
	}
	// About 4 MiB per checkpoint (2.4 MiB static pages plus a second of first writes): 512 MiB keeps two minutes at full
	// density before the list starts to thin out.
	inline constexpr u64 memory_budget = 512ull << 20;

	struct point
	{
		u32 index = 0, match = 0, frame = 0, round = 0;
		bool pinned = false;
		u64 bytes = 0;
	};

	// Only the first preimage of each page is used by a restore. A later journal containing no new pages stays compressed.
	struct journal_coverage
	{
		std::unordered_set<u32> seen;
		bool include(std::span<const u32> pages);
	};

	// Whether boundary `index` takes a checkpoint: only on fight boundaries while the recording plays both sides, since
	// between rounds the render thread drives shared state.
	constexpr bool capture_due(bool watching, bool fighting, bool round_start, bool have_newest, u32 newest_index,
		u32 index) noexcept
	{
		if (!watching || !fighting)
			return false;
		if (!have_newest)
			return true;
		if (index <= newest_index)
			return false;
		return round_start || index - newest_index >= spacing;
	}

	// The checkpoint a seek to `frame` of `match` restores: the newest one at or before that frame; for a frame before the
	// first checkpoint of the match, the first one (the earliest moment that can still be shown).
	std::optional<std::size_t> restore_choice(std::span<const point> points, u32 match, u32 frame, bool exact = false) noexcept;

	// The pinned checkpoint at the start of `round` of `match`, if it is still held.
	std::optional<std::size_t> round_choice(std::span<const point> points, u32 match, u32 round) noexcept;

	// The checkpoint to remove while over budget: never the first or newest, unpinned ones with the closest neighbours
	// first.
	std::optional<std::size_t> eviction_choice(std::span<const point> points, u64 total, u64 budget) noexcept;

	// A seek step of `delta` frames from `base` (the pending target while a seek is still running, so repeated presses add
	// up and the newest target wins), clamped to the match: never before its first frame, never past `last`.
	constexpr u32 step_target(u32 base, s32 delta, u32 last) noexcept
	{
		const auto target = static_cast<std::int64_t>(base) + delta;
		if (target <= 0)
			return 0;
		return static_cast<u64>(target) >= last ? last : static_cast<u32>(target);
	}

	// Hold-to-repeat for rewind and fast forward; a second button or release stops it.
	struct repeat
	{
		u16 button = 0;
		u64 next_ms = 0;

		u16 poll(u16 held, u16 pressed, u16 buttons, u64 now_ms) noexcept;
		void clear() noexcept;
	};
} // namespace pbd::replay_rewind
