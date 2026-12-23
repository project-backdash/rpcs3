#pragma once

#include "Emu/PBD/core/practice/pbd_movement_sequence.h"

namespace pbd::practice::movement
{
	inline input_sequence generate(preset kind, std::uint32_t wavedash_speed = default_wavedash_speed)
	{
		input_sequence out;
		const auto size = [&]
		{
			return static_cast<std::uint32_t>(out.frames.size());
		};
		if (kind == preset::backdash_cancel)
		{
			// b, n once, then b (held), db, b, n repeated: the lead-in b, n and the loop's long b make the first backdash; the
			// down-back cancels it, and its b, n and the next long b make the next one.
			append(out.frames, {{back, dash_tap_frames}, {0, dash_gap_frames}});
			out.loop_start = size();
			append(out.frames, {{back, dash_hold_frames}, {static_cast<std::uint16_t>(down | back), dash_cancel_frames}, {back, dash_release_frames},
								   {0, dash_neutral_frames}});
			out.dash_way = back;
		}
		else if (kind == preset::forward_dash)
		{
			// f, n repeated: every tap after the first is the second f of a dash.
			append(out.frames, {{forward, forward_dash_tap_frames}, {0, forward_dash_gap_frames}});
			out.dash_way = forward;
		}
		else if (is_wavedash(kind))
		{
			// Consecutive crouch dashes: f, n, d, df, the release forward, n, and the whole crouch dash again; the rest makes the
			// next forward a fresh press.
			const auto rhythm = wavedash_passes(wavedash_speed);
			for (std::size_t i = 0; i < rhythm.count; ++i)
			{
				const auto& pass = rhythm.passes[i];
				append(out.frames, {{forward, pass.forward_frames}, {0, pass.neutral_frames}, {down, pass.down_frames},
									   {static_cast<std::uint16_t>(down | forward), pass.down_forward_frames}, {forward, pass.release_frames}, {0, pass.rest_frames}});
				if (rhythm.count > 1)
					out.pass_ends.push_back(size());
			}
			out.flow_at = rhythm.passes[0].entry();
			out.flow_neutral_frames = rhythm.passes[0].neutral_frames;
			out.flow_return_frames = rhythm.passes[0].release_frames;
		}
		else if (kind == preset::backdash)
			append(out.frames, {{back, dash_tap_frames}, {0, dash_gap_frames}, {back, dash_hold_frames}});
		else if (kind == preset::sidestep_left || kind == preset::sidestep_right)
		{
			out.sideways = true;
			out.tap = true;
			append(out.frames, {{kind == preset::sidestep_left ? own_left : own_right, sideways_tap_frames}});
		}
		else if (kind == preset::sidewalk_left || kind == preset::sidewalk_right)
		{
			out.sideways = true;
			out.held = true;
			const std::uint16_t way = kind == preset::sidewalk_left ? own_left : own_right;
			append(out.frames, {{way, sideways_tap_frames}, {0, sidewalk_gap_frames}});
			out.loop_start = size();
			append(out.frames, {{way, 1}});
		}
		else if (kind == preset::crouch)
		{
			out.held = true;
			append(out.frames, {{down, 1}});
		}
		else if (kind == preset::jump_back)
		{
			append(out.frames, {{static_cast<std::uint16_t>(up | back), jump_back_hold_frames}, {0, jump_back_cycle_frames - jump_back_hold_frames}});
			out.rest_each_pass = true;
		}
		out.once = is_one_shot(kind);
		if (!out.empty() && !out.flow_at && !out.rest_each_pass)
			out.flow_at = size();
		return out;
	}

	// Offense's Movement Technique played on its own; Backdash repeats one whole backdash each time the dummy is back
	// at rest.
	inline constexpr std::uint32_t repeated_backdash_frames = 30;
	static_assert(repeated_backdash_frames > backdash_frames && repeated_backdash_frames <= gap_overrun_limit_frames,
		"a repeated backdash ends on neutral, so each one starts with a fresh back");
	inline input_sequence technique_sequence(preset kind, std::uint32_t wavedash_speed = default_wavedash_speed)
	{
		if (kind != preset::backdash)
			return generate(is_technique(kind) ? kind : preset::none, wavedash_speed);
		input_sequence out;
		append(out.frames, {{back, dash_tap_frames}, {0, dash_gap_frames}, {back, dash_hold_frames}, {0, repeated_backdash_frames - backdash_frames}});
		out.rest_each_pass = true;
		return out;
	}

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
			return 1;
		if (input == reaction_input::low_block)
			return 3;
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
	inline input_sequence reaction_sequence(reaction_input input)
	{
		switch (input)
		{
		case reaction_input::backdash: return generate(preset::backdash);
		case reaction_input::sidestep_left: return generate(preset::sidestep_left);
		case reaction_input::sidestep_right: return generate(preset::sidestep_right);
		case reaction_input::sidewalk_left: return generate(preset::sidewalk_left);
		case reaction_input::sidewalk_right: return generate(preset::sidewalk_right);
		case reaction_input::crouch: return generate(preset::crouch);
		case reaction_input::standing_block:
		case reaction_input::low_block:
		{
			// Use Crouch's held interval. The native route supplies the guard for its duration.
			input_sequence hold;
			hold.held = true;
			hold.frames.push_back(0);
			return hold;
		}
		case reaction_input::fuzzy_duck: break;
		}
		input_sequence out;
		append(out.frames, {{down, fuzzy_duck_frames}});
		out.once = true;
		out.flow_at = static_cast<std::uint32_t>(out.frames.size());
		return out;
	}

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
	inline pass_span pass_at(const input_sequence& movement, std::uint32_t position) noexcept
	{
		const auto size = static_cast<std::uint32_t>(movement.frames.size());
		std::uint32_t start = 0;
		for (const auto end : movement.pass_ends)
		{
			if (position < end || end >= size)
				return {start, end};
			start = end;
		}
		return {start, size};
	}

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
	inline gap_frame gap_word(const input_sequence& movement, std::uint32_t& position, std::uint32_t& remaining, std::uint32_t& overrun,
		screen_side side, bool hold = false, std::uint32_t flow_at = 0) noexcept
	{
		const auto size = static_cast<std::uint32_t>(movement.frames.size());
		if (!size)
		{
			position = 0;
			if (!remaining)
				return {0, true};
			--remaining;
			return {0, false};
		}
		if (position > size)
			position = size;
		// A one-shot's motion is the whole of its run.
		if (movement.once && position == size)
			remaining = 0;
		const auto pass = pass_at(movement, position);
		if (flow_at && pass.start + flow_at <= pass.end && position == pass.start + flow_at && remaining <= pass.end - position)
		{
			position = 0;
			remaining = 0;
			return {0, true, true};
		}
		const bool waiting = movement.once && position == 0;
		if (!remaining && !waiting && (at_pass_boundary(movement, position) || overrun >= gap_overrun_limit_frames))
		{
			position = 0;
			return {0, true};
		}
		if (waiting && remaining > size)
		{
			--remaining;
			return {0, false};
		}
		if (hold && at_pass_start(movement, position))
		{
			if (remaining)
				--remaining;
			position = 0;
			return {0, false};
		}
		if (remaining)
			--remaining;
		else
			++overrun;
		if (position == size)
			position = movement.loop_start < size ? movement.loop_start : 0;
		const std::uint16_t word = movement.frames[position++];
		return {sequence_word(movement, word, side), false};
	}

} // namespace pbd::practice::movement
