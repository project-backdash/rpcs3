#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace pbd::practice
{
	enum class wakeup_option : std::uint8_t
	{
		stand_up,
		stay_down,
		back_roll,
		forward_roll,
		side_roll_up,
		side_roll_down,
		rising_low_kick,
		rising_mid_kick,
		toe_kick,
		spring_kick,
		quick_roll_up,
		quick_roll_down,
		quick_roll_back,
		spring_forward,
		random
	};
	inline constexpr std::uint32_t wakeup_option_count = 15;
	inline constexpr std::array<std::string_view, wakeup_option_count> wakeup_names{
		"Stand Up", "Stay Down", "Back Roll", "Forward Roll", "Side Roll to Background", "Side Roll to Foreground",
		"Rising Low Kick", "Rising Mid Kick", "Toe Kick", "Spring Kick", "Tech Roll to Background", "Tech Roll to Foreground",
		"Quick Roll Back", "Spring Forward", "Random"};
	// The menu's rows. The stored values stay the enum's: Quick Roll Back, which Back Roll covers, is no longer offered,
	// and a saved Quick Roll Back plays Back Roll.
	inline constexpr std::array<wakeup_option, wakeup_option_count - 1> wakeup_menu{
		wakeup_option::stand_up, wakeup_option::stay_down, wakeup_option::back_roll, wakeup_option::forward_roll,
		wakeup_option::side_roll_up, wakeup_option::side_roll_down, wakeup_option::rising_low_kick,
		wakeup_option::rising_mid_kick, wakeup_option::toe_kick, wakeup_option::spring_kick,
		wakeup_option::quick_roll_up, wakeup_option::quick_roll_down, wakeup_option::spring_forward,
		wakeup_option::random};
	constexpr std::uint32_t wakeup_menu_row(wakeup_option option) noexcept
	{
		if (option == wakeup_option::quick_roll_back)
			option = wakeup_option::back_roll;
		for (std::uint32_t row = 0; row < wakeup_menu.size(); ++row)
			if (wakeup_menu[row] == option)
				return row;
		return 0;
	}

	enum class ground_position : std::uint8_t
	{
		unknown,
		face_up_feet_toward,
		face_up_feet_away,
		face_down_feet_toward,
		face_down_feet_away
	};

	constexpr bool wakeup_available(wakeup_option option, ground_position position) noexcept
	{
		if (option >= wakeup_option::random)
			return false;
		return (option != wakeup_option::toe_kick && option != wakeup_option::spring_kick) ||
		       position == ground_position::face_up_feet_toward;
	}

	// The caller supplies the random word once per knockdown. This selection never draws the game's random numbers.
	constexpr wakeup_option resolve_wakeup(
		wakeup_option option, ground_position position, std::uint32_t random_word = 0, bool can_tech = true) noexcept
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

	constexpr std::optional<std::uint32_t> wakeup_native_action(wakeup_option option) noexcept
	{
		switch (option)
		{
		case wakeup_option::quick_roll_down: return 6;
		case wakeup_option::quick_roll_up: return 7;
		case wakeup_option::spring_forward: return 8;
		case wakeup_option::quick_roll_back: return 9;
		default: return {};
		}
	}

	struct wakeup_inputs
	{
		wakeup_option option = wakeup_option::stand_up;
		std::optional<std::uint32_t> native_action;
		// Opponent-relative canonical words. A tech that reaches the floor uses Stand Up.
		std::array<std::uint16_t, 2> words{0x1000, 0};
		std::uint32_t count = 1;
	};

	constexpr wakeup_inputs choose_wakeup_input(wakeup_option requested, ground_position position,
		bool can_tech, std::uint32_t random_word = 0) noexcept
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
		case wakeup_option::back_roll: out.words[0] = 0x8000; break;
		case wakeup_option::forward_roll: out.words[0] = 0x2000; break;
		case wakeup_option::side_roll_up: out.words[0] = 0x0080; break;
		case wakeup_option::side_roll_down: out.words[0] = 0x4080; break;
		case wakeup_option::rising_low_kick: out.words[0] = 0x0040; break;
		case wakeup_option::rising_mid_kick: out.words[0] = 0x0020; break;
		case wakeup_option::toe_kick: out.words[0] = 0x4020; break;
		case wakeup_option::spring_kick:
			out.words = {0x8000, 0x0060};
			out.count = 2;
			break;
		default: break;
		}
		return out;
	}

	// Floor input starts on the first actionable floor frame. Once started, the roll's follow-up is consecutive,
	// even if its opening input has left the lying pose. A new knockdown, Restart or rewind resets this sequence.
	struct floor_wakeup
	{
		wakeup_inputs plan;
		std::uint32_t given = 0;
		std::uint32_t waited = 0;
		bool started = false, responded = false;

		std::optional<std::uint16_t> next(bool on_floor, bool actionable, bool response = true) noexcept
		{
			if (!started)
			{
				if (!on_floor || !actionable)
					return {};
				started = true;
			}
			if (plan.option == wakeup_option::stay_down)
				return on_floor ? std::optional<std::uint16_t>(std::uint16_t{}) : std::nullopt;
			if (given && response) responded = true;
			if (given >= plan.count || given >= plan.words.size())
			{
				// A character can lack a shared ground attack. If its opening never starts, use Stand Up.
				if (!responded && on_floor && actionable && ++waited >= 8) return std::uint16_t{0x1000};
				return {};
			}
			return plan.words[given++];
		}
		void reset(wakeup_inputs next_plan = {}) noexcept
		{
			plan = next_plan;
			given = 0;
			waited = 0;
			started = responded = false;
		}
	};

	struct wakeup_observation
	{
		std::uint32_t allocation = 0, counter = 0;
		bool on_floor = false, actionable = false, standing = false;
		ground_position position = ground_position::unknown;
		bool knocked_down = false, recovering = false;
	};
	struct wakeup_controller
	{
		floor_wakeup floor;
		wakeup_option choice = wakeup_option::stand_up;
		wakeup_option requested = wakeup_option::stand_up;
		std::optional<std::uint32_t> counter;
		std::uint32_t random_word = 0;
		std::uint16_t word = 0;
		bool armed = false, engaged = false, active = false;
		void reset() noexcept { *this = {}; }
		void arm(wakeup_option wanted, std::uint32_t seed = 0) noexcept
		{
			reset();
			requested = wanted; random_word = seed;
			choice = resolve_wakeup(wanted, ground_position::face_up_feet_toward, seed);
			armed = true;
		}
		// A landing tech is the stock action, read while the fighter lands: flag 4 is already set then, so the action
		// stays offered until the floor's input window opens (floor.started), when a missed tech becomes Stand Up.
		std::optional<std::uint32_t> native_action() const noexcept
		{
			return armed && engaged && !floor.started ? wakeup_native_action(choice) : std::nullopt;
		}
		std::optional<std::uint16_t> sample(const wakeup_observation& now) noexcept
		{
			if (now.standing) { reset(); return {}; }
			if (!armed) return {};
			if (now.knocked_down || now.on_floor) engaged = true;
			if ((!active || !floor.started) && now.on_floor)
			{
				active = true;
				const bool pick_again = requested == wakeup_option::random &&
				                        (!wakeup_available(choice, now.position) || wakeup_native_action(choice));
				floor.reset(choose_wakeup_input(pick_again ? wakeup_option::random : choice, now.position, false, random_word));
			}
			if (!active) return {};
			if (counter && now.counter == *counter) return word;
			if (counter && now.counter != *counter + 1) { reset(); return {}; }
			counter = now.counter;
			word = floor.next(now.on_floor, now.actionable, !now.on_floor || now.recovering).value_or(0);
			return word;
		}
	};

	// Standing (0), Crouching (2) and landing techs (6-9) never guard.
	// Other Dummy Actions, including unknown values, retain the game's guard behavior.
	constexpr bool dummy_action_guards(std::uint32_t action) noexcept
	{
		return action != 0 && action != 2 && (action < 6 || action > 9);
	}

	// The current move's flags supply the actor's guard bits on move entry and each frame: one for high and mid attacks,
	// one for low attacks.
	inline constexpr std::uint32_t guard_bits = 0x18;
	constexpr std::uint32_t without_guard(std::uint32_t flags) noexcept
	{
		return flags & ~guard_bits;
	}

	// Entering a neutral move clears guard only when the move allows it and automatic guard is disabled.
	// Stand-up moves never allow it; Controller wake-up also retains guard, so non-guarding actions need it cleared through get-up.
	struct getup_guard_rule
	{
		std::uint64_t generation = 0;
		std::uint32_t counter = 0;
		bool rising = false, clear = false;

		// Clear guard during get-up and once at its ending boundary for the final stance.
		// The caller supplies a guarding action when the chosen action is unreadable.
		constexpr bool boundary(bool down, bool standing, std::uint32_t chosen_action, std::uint64_t now_generation,
			std::uint32_t now_counter) noexcept
		{
			if (now_generation != generation)
				rising = clear = false;
			if (down)
				rising = true;
			else if (standing)
				rising = false;
			const bool ending = clear, removes = !dummy_action_guards(chosen_action);
			clear = rising && removes;
			generation = now_generation;
			counter = now_counter;
			return clear || (ending && removes);
		}
		// Move-entry clearing expires after one game frame or a lifetime change.
		constexpr bool entered(std::uint64_t now_generation, std::uint32_t now_counter) const noexcept
		{
			return clear && now_generation == generation && now_counter - counter <= 1;
		}
	};
} // namespace pbd::practice
