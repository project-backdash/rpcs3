#pragma once

#include "Emu/PBD/core/match/pbd_set_length.h"

#include <array>
#include <cstdint>
#include <optional>

namespace pbd::rematch
{
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	inline constexpr u64 max_serial = 9007199254740991ull;

	// The game's five round times, by index, and the life that both players start with in a set, in percent.
	inline constexpr u32 max_time_index = 4, full_handicap = 100;

	struct selection
	{
		std::array<u32, 2> rows{};
		u32 stage = 0;
		bool operator==(const selection&) const = default;
	};
	struct options
	{
		u32 rounds = set_length::rounds_per_game, time_index = 0;
		std::array<u32, 2> handicap{full_handicap, full_handicap};
		bool operator==(const options&) const = default;
	};
	struct sealed_state
	{
		u32 game = 0, end_frame = 0;
		u64 epoch = 0;
		selection selected;
		options rules;
		bool operator==(const sealed_state&) const = default;
	};
	struct load
	{
		u32 previous_game = 0, next_game = 0, end_frame = 0;
		u64 epoch = 0;
		selection selected;
		options rules;
		bool random_stage = false;
		// Change character: the previous game's loser picks again in the stock select. A drawn game has no loser, so a
		// repick never comes with a draw.
		std::optional<u32> repick{};
		bool operator==(const load&) const = default;
	};
	enum class error
	{
		none,
		invalid_state,
		invalid_load,
		stale_game,
		stale_epoch,
		changed_end,
		changed_fighters,
		changed_options,
		changed_stage,
		repick_after_draw
	};

	struct readiness_gate
	{
		bool announce = false, hold = false;
	};
	// A valid resource handle may be held, but an absent or stale handle must retain the stock predicate's cleanup.
	readiness_gate gate_resource(bool peer_rematch, bool spectator_hold, bool valid_handle, bool ready, bool peer_hold);
	bool valid(const selection& value);
	bool valid(const options& value);
	bool valid(const sealed_state& value);
	bool valid(const load& value);
	// What a game started from this load must apply: the frozen rows and stage, except the row of the side that picks again.
	bool matches(const load& value, const selection& applied);
	error validate(const load& requested, const sealed_state& previous, bool draw, bool next_set = false);
} // namespace pbd::rematch
