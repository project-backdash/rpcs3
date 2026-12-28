#include "Emu/PBD/core/practice/pbd_movement_presets.h"

namespace pbd::practice::movement
{
	input_sequence generate(preset kind, std::uint32_t wavedash_speed)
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
				append(out.frames,
					{{forward, pass.forward_frames}, {0, pass.neutral_frames}, {down, pass.down_frames},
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

	input_sequence technique_sequence(preset kind, std::uint32_t wavedash_speed)
	{
		if (kind != preset::backdash)
			return generate(is_technique(kind) ? kind : preset::none, wavedash_speed);
		input_sequence out;
		append(out.frames, {{back, dash_tap_frames}, {0, dash_gap_frames}, {back, dash_hold_frames}, {0, repeated_backdash_frames - backdash_frames}});
		out.rest_each_pass = true;
		return out;
	}

	input_sequence reaction_sequence(reaction_input input)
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

	pass_span pass_at(const input_sequence& movement, std::uint32_t position) noexcept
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

	gap_frame gap_word(const input_sequence& movement, std::uint32_t& position, std::uint32_t& remaining, std::uint32_t& overrun,
		screen_side side, bool hold, std::uint32_t flow_at) noexcept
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
		// A one-shot ends with its motion.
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
