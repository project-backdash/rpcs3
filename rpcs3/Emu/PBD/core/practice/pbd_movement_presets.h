#pragma once

#include "Emu/PBD/core/practice/pbd_movement_sequence.h"
#include "Emu/PBD/core/practice/pbd_practice_guard.h"

namespace pbd::practice::movement
{
	input_sequence generate(preset kind, std::uint32_t wavedash_speed = default_wavedash_speed);

	// Offense's Movement Technique played on its own; Backdash repeats one whole backdash each time the dummy is back
	// at rest.
	inline constexpr std::uint32_t repeated_backdash_frames = 30;
	static_assert(repeated_backdash_frames > backdash_frames && repeated_backdash_frames <= gap_overrun_limit_frames,
		"a repeated backdash ends on neutral, so each one starts with a fresh back");
	input_sequence technique_sequence(preset kind, std::uint32_t wavedash_speed = default_wavedash_speed);

	// Offense's movement inputs for Action After a Hit or Block, each played once after the counted contact.
	enum class reaction_input : std::uint8_t
	{
		backdash,
		sidestep_left,
		sidestep_right,
		sidewalk_left,
		sidewalk_right,
		crouch,
		fuzzy_duck,
		standing_block,
		low_block
	};
	inline constexpr std::uint32_t reaction_input_count = 9;
	// The game's guard actions do not require a directional input.
	inline constexpr std::optional<std::uint32_t> reaction_guard_action(reaction_input input) noexcept
	{
		if (input == reaction_input::standing_block)
			return dummy_action::standing_guard;
		if (input == reaction_input::low_block)
			return dummy_action::crouching_guard;
		return std::nullopt;
	}
	inline constexpr std::uint32_t fuzzy_duck_frames = 8;
	inline constexpr const char* reaction_input_name(reaction_input input) noexcept
	{
		switch (input)
		{
		case reaction_input::backdash: return "Backdash";
		case reaction_input::sidestep_left: return "Sidestep Left";
		case reaction_input::sidestep_right: return "Sidestep Right";
		case reaction_input::sidewalk_left: return "Sidewalk Left";
		case reaction_input::sidewalk_right: return "Sidewalk Right";
		case reaction_input::crouch: return "Crouch";
		case reaction_input::fuzzy_duck: return "Fuzzy Duck";
		case reaction_input::standing_block: return "Standing Block";
		case reaction_input::low_block: return "Low Block";
		}
		return "Backdash";
	}
	input_sequence reaction_sequence(reaction_input input);

	// Whether `position` is a pass boundary of the loop; a stale cursor counts as a pass end.
	inline bool at_pass_boundary(const input_sequence& movement, std::uint32_t position) noexcept
	{
		return position == 0 || position >= movement.frames.size() ||
		       std::find(movement.pass_ends.begin(), movement.pass_ends.end(), position) != movement.pass_ends.end();
	}

	// The pass the frame at `position` belongs to: where it starts and ends in the sequence (a cursor at the end belongs to the last).
	struct pass_span
	{
		std::uint32_t start = 0, end = 0;
	};
	pass_span pass_at(const input_sequence& movement, std::uint32_t position) noexcept;

	// Whether the dummy may be held for readiness here (gap_word's hold): between two passes, never inside a held input.
	inline bool at_pass_start(const input_sequence& movement, std::uint32_t position) noexcept
	{
		return !movement.frames.empty() && (position == 0 || (!movement.held && at_pass_boundary(movement, position)));
	}

	// As at_pass_start, and the pass is due now: a one-shot waits on neutral for the interval until its motion would end
	// with it, and only then does the dummy need to be ready.
	inline bool pass_due(const input_sequence& movement, std::uint32_t position, std::uint32_t remaining) noexcept
	{
		return at_pass_start(movement, position) && !(movement.once && position == 0 && remaining > movement.frames.size());
	}

	// With no action to play: whether the movement plays at all. A one-shot plays only before an action (or once after a
	// contact), so alone it does not play and the dummy follows the stock Dummy Action.
	inline bool plays_alone(const input_sequence& movement) noexcept
	{
		return !movement.once;
	}

	// One frame of the gap between two actions for a dummy on `side`. The gap ends between passes with the cursor back
	// at 0, or hands over in the same frame when an action may flow from the movement.
	struct gap_frame
	{
		std::uint16_t word = 0;
		bool done = false;
		bool flow = false;
	};
	gap_frame gap_word(const input_sequence& movement, std::uint32_t& position, std::uint32_t& remaining, std::uint32_t& overrun,
		screen_side side, bool hold = false, std::uint32_t flow_at = 0) noexcept;
} // namespace pbd::practice::movement
