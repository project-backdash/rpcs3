#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/practice/pbd_practice_guard.h"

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
	wakeup_option resolve_wakeup(
		wakeup_option option, ground_position position, std::uint32_t random_word = 0, bool can_tech = true) noexcept;

	constexpr std::optional<std::uint32_t> wakeup_native_action(wakeup_option option) noexcept
	{
		switch (option)
		{
		case wakeup_option::quick_roll_down: return dummy_action::quick_roll_down;
		case wakeup_option::quick_roll_up: return dummy_action::quick_roll_up;
		case wakeup_option::spring_forward: return dummy_action::spring_forward;
		case wakeup_option::quick_roll_back: return dummy_action::quick_roll_back;
		default: return {};
		}
	}

	struct wakeup_inputs
	{
		wakeup_option option = wakeup_option::stand_up;
		std::optional<std::uint32_t> native_action;
		// Opponent-relative words, Right toward the opponent. A tech that reaches the floor uses Stand Up.
		std::array<std::uint16_t, 2> words{pad_bits::up, 0};
		std::uint32_t count = 1;
	};

	wakeup_inputs choose_wakeup_input(wakeup_option requested, ground_position position,
		bool can_tech, std::uint32_t random_word = 0) noexcept;

	// Floor input starts on the first actionable floor frame. Once started, the roll's follow-up is consecutive,
	// even if its opening input has left the lying pose. A new knockdown, Restart or rewind resets this sequence.
	struct floor_wakeup
	{
		wakeup_inputs plan;
		std::uint32_t given = 0;
		std::uint32_t waited = 0;
		bool started = false, responded = false;

		std::optional<std::uint16_t> next(bool on_floor, bool actionable, bool response = true) noexcept;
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
		void reset() noexcept
		{
			*this = {};
		}
		void arm(wakeup_option wanted, std::uint32_t seed = 0) noexcept
		{
			reset();
			requested = wanted;
			random_word = seed;
			choice = resolve_wakeup(wanted, ground_position::face_up_feet_toward, seed);
			armed = true;
		}
		// A landing tech is the stock action, read while the fighter lands: flag 4 is already set then, so the action
		// stays offered until the floor's input window opens (floor.started), when a missed tech becomes Stand Up.
		std::optional<std::uint32_t> native_action() const noexcept
		{
			return armed && engaged && !floor.started ? wakeup_native_action(choice) : std::nullopt;
		}
		std::optional<std::uint16_t> sample(const wakeup_observation& now) noexcept;
	};

	// Standing, Crouching and the landing techs never guard.
	// Other Dummy Actions, including unknown values, retain the game's guard behavior.
	constexpr bool dummy_action_guards(std::uint32_t action) noexcept
	{
		const bool tech = action >= dummy_action::quick_roll_down && action <= dummy_action::quick_roll_back;
		return action != dummy_action::standing && action != dummy_action::crouching && !tech;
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
