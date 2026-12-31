#pragma once

#include "Emu/PBD/core/match/pbd_rematch.h"
#include "Emu/PBD/core/match/pbd_load_gates.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include <optional>

class ppu_thread;

namespace pbd::rematch
{
	enum class progress
	{
		waiting,
		loading,
		complete,
		refused
	};
	struct native_result
	{
		progress state = progress::waiting;
		const char* reason = "";
	};
	bool capture_options(ppu_thread& owner, options& out, bool initial_select = false) noexcept;
	inline constexpr bool within_load_limit(u32 first, u32 boundary, bool repick, u32 gated_ticks, bool reached_battle = false) noexcept
	{
		// Boundaries from the previous game's end for a load that goes straight to VS.
		constexpr u32 load_boundaries = 4096;
		// A repick also plays the stock select: the chooser's character countdown (a set admits at most 99 s), its zero press and the
		// handicap, and the stage the stage owner's PC steers through at most two lists.
		constexpr u32 repick_boundaries = load_boundaries + 99 * 60 + 2048;
		// Only the neutral ticks on gated screens can add to the limit.
		const auto limit = (repick ? repick_boundaries : load_boundaries) + gated_ticks;
		// The last loading tick may have reached battle. Its readback still has to match the request.
		return boundary >= first && (reached_battle || boundary - first <= limit);
	}
	// A repick runs the stock select, which can keep the listed stage number in battle.
	constexpr bool loaded_selection(const selection& expected, std::optional<u32> repick, const selection& actual) noexcept
	{
		return (repick == 0 || actual.rows[0] == expected.rows[0]) && (repick == 1 || actual.rows[1] == expected.rows[1]) &&
		       (repick ? stage_rule::played(actual.stage) : actual.stage) == expected.stage;
	}

	class native_load
	{
		struct target
		{
			selection selected;
			options rules;
			std::optional<u32> repick;
			bool initial_select = false;
			load_gates gates{};
			bool requested = false; // the stock load was asked for, or a repick's select has begun: the battle comes next
		};
		std::optional<target> pending;
		u64 generation = 0;
		u32 first_boundary = 0;

	public:
		bool active() const
		{
			return pending.has_value();
		}
		// A load without a repick replaces the select with the stock resource request and goes straight to VS, behind the loading
		// card. A repick runs the stock select in the open: this only follows it to the battle and checks what it applied there.
		bool straight_to_vs() const
		{
			return pending && !pending->repick;
		}
		bool arm(const load& value, const sealed_state& previous, bool draw, u64 runtime, u32 boundary, bool next_set = false);
		bool arm_start(const selection& selected, const options& rules, u64 runtime, u32 boundary);
		native_result advance(ppu_thread& owner, u32 boundary) noexcept;
	};
} // namespace pbd::rematch
