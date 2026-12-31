#include "Emu/PBD/core/practice/pbd_movement_transitions.h"

namespace pbd::practice::movement
{
	flow_plan plan_flow(const input_sequence& movement, std::span<const std::uint16_t> take, screen_side side,
		wavedash_end end, dash_end dash, bool keep_wait) noexcept
	{
		flow_plan plan;
		plan.at = movement.flow_at;
		while (!keep_wait && plan.first < take.size() && take[plan.first] == 0)
			++plan.first;
		const std::uint16_t first = plan.first < take.size() ? take[plan.first] : std::uint16_t{0};
		if (movement.tap && plan.at > 1 && joins(sequence_word(movement, movement.frames[plan.at - 1], side), play_word(first, side)))
		{
			--plan.at;
			plan.release_frames = 1;
		}
		if (movement.dash_way)
		{
			if (dash == dash_end::stop_first)
				plan.neutral_frames = dash_stop_neutral_frames;
			else if (rolls_into(movement.dash_way, first))
				while (plan.at > movement.loop_start + 1 && movement.frames[plan.at - 1] == 0)
					--plan.at;
			return plan;
		}
		plan.neutral_frames = movement.flow_neutral_frames;
		if (!plan.neutral_frames || end == wavedash_end::crouch_dash)
			return plan;
		plan.lead_word = end == wavedash_end::forward ? forward : back;
		plan.lead_frames = movement.flow_return_frames;
		if (joins(plan.lead_word, first) && !rolls_into(plan.lead_word, first))
		{
			if (plan.lead_frames > 1)
				--plan.lead_frames;
			plan.release_frames = 1;
		}
		return plan;
	}

	void movement_pause::observe(bool hit, std::optional<bool> rest) noexcept
	{
		capped = false;
		if (hit)
		{
			active = true;
			left = rest == false;
			waited = 0;
			return;
		}
		if (!active)
			return;
		++waited;
		left = left || rest == false;
		if (back_at_rest(rest, left, waited))
			active = false;
		else if (waited >= settle_cap_frames)
		{
			active = false;
			capped = true;
		}
	}

	contact_tracker::event contact_tracker::observe(bool hit, std::optional<bool> rest, facing now, bool contacted, bool free_next) noexcept
	{
		const bool left_rest = previous_rest == true && rest == false;
		previous_rest = rest;
		if (hit || left_rest || contacted)
		{
			const bool first = !pending;
			series_hit = (!first && series_hit) || hit;
			// Leaving rest before a contact, as a change of stance does, says nothing about the recovery from it.
			left = (!first && !hit && !contacted && left) || rest == false;
			pending = true;
			waited = 0;
			return first ? event::contact : event::none;
		}
		if (!pending)
			return event::none;
		++waited;
		left = left || rest == false;
		const bool recovered = free_next || (rest ? back_at_rest(rest, left, waited) : waited >= settle_fallback_frames);
		if (recovered && !faces_away(now))
		{
			pending = false;
			return event::ready;
		}
		if (waited >= settle_cap_frames)
		{
			pending = false;
			return event::dropped;
		}
		return event::none;
	}
} // namespace pbd::practice::movement
