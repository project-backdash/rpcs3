#include "Emu/PBD/core/practice/pbd_practice_wakeup.h"

namespace pbd::practice
{
	wakeup_option resolve_wakeup(
		wakeup_option option, ground_position position, std::uint32_t random_word, bool can_tech) noexcept
	{
		if (option == wakeup_option::quick_roll_back)
			option = wakeup_option::back_roll;
		if (option != wakeup_option::random)
			return wakeup_available(option, position) ? option : wakeup_option::stand_up;
		std::array<wakeup_option, wakeup_option_count - 1> available{};
		std::uint32_t count = 0;
		for (std::uint32_t at = 0; at < available.size(); ++at)
		{
			const auto candidate = static_cast<wakeup_option>(at);
			if (candidate != wakeup_option::quick_roll_back && wakeup_available(candidate, position) &&
				(can_tech || candidate < wakeup_option::quick_roll_up))
				available[count++] = candidate;
		}
		return available[random_word % count];
	}

	wakeup_inputs choose_wakeup_input(wakeup_option requested, ground_position position,
		bool can_tech, std::uint32_t random_word) noexcept
	{
		wakeup_inputs out;
		out.option = resolve_wakeup(requested, position, random_word, can_tech);
		out.native_action = wakeup_native_action(out.option);
		if (out.native_action)
		{
			if (!can_tech)
			{
				out.option = wakeup_option::stand_up;
				out.native_action.reset();
			}
			return out;
		}
		switch (out.option)
		{
		case wakeup_option::stay_down:
			out.words = {};
			out.count = 0;
			break;
		case wakeup_option::back_roll: out.words[0] = pad_bits::left; break;
		case wakeup_option::forward_roll: out.words[0] = pad_bits::right; break;
		case wakeup_option::side_roll_up: out.words[0] = pad_bits::square; break;
		case wakeup_option::side_roll_down: out.words[0] = pad_bits::down | pad_bits::square; break;
		case wakeup_option::rising_low_kick: out.words[0] = pad_bits::cross; break;
		case wakeup_option::rising_mid_kick: out.words[0] = pad_bits::circle; break;
		case wakeup_option::toe_kick: out.words[0] = pad_bits::down | pad_bits::circle; break;
		case wakeup_option::spring_kick:
			out.words = {pad_bits::left, pad_bits::cross | pad_bits::circle};
			out.count = 2;
			break;
		default: break;
		}
		return out;
	}

	std::optional<std::uint16_t> floor_wakeup::next(bool on_floor, bool actionable, bool response) noexcept
	{
		if (!started)
		{
			if (!on_floor || !actionable)
				return {};
			started = true;
		}
		if (plan.option == wakeup_option::stay_down)
			return on_floor ? std::optional<std::uint16_t>(std::uint16_t{}) : std::nullopt;
		if (given && response)
			responded = true;
		if (given >= plan.count || given >= plan.words.size())
		{
			// A character can lack a shared ground attack. If its opening never starts, use Stand Up.
			if (!responded && on_floor && actionable && ++waited >= 8)
				return pad_bits::up;
			return {};
		}
		return plan.words[given++];
	}

	std::optional<std::uint16_t> wakeup_controller::sample(const wakeup_observation& now) noexcept
	{
		if (now.standing)
		{
			reset();
			return {};
		}
		if (!armed)
			return {};
		if (now.knocked_down || now.on_floor)
			engaged = true;
		if ((!active || !floor.started) && now.on_floor)
		{
			active = true;
			const bool pick_again = requested == wakeup_option::random &&
			                        (!wakeup_available(choice, now.position) || wakeup_native_action(choice));
			floor.reset(choose_wakeup_input(pick_again ? wakeup_option::random : choice, now.position, false, random_word));
		}
		if (!active)
			return {};
		if (counter && now.counter == *counter)
			return word;
		if (counter && now.counter != *counter + 1)
		{
			reset();
			return {};
		}
		counter = now.counter;
		word = floor.next(now.on_floor, now.actionable, !now.on_floor || now.recovering).value_or(0);
		return word;
	}
} // namespace pbd::practice
