#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace pbd::practice
{
	// Guard variants alternate the Guard All and Standing Dummy Actions.
	// The dummy's input and its automatic guard read this action each frame.
	enum class guard_option : std::uint8_t
	{
		game,
		after_first_hit,
		random
	};
	inline constexpr std::uint32_t guard_option_count = 3;
	// The game's own values for its Dummy Action option. The landing techs are not in the menu's list; Wake-up uses them.
	namespace dummy_action
	{
		inline constexpr std::uint32_t standing = 0, standing_guard = 1, crouching = 2, crouching_guard = 3, guard_all = 4, neutral_guard = 5;
		inline constexpr std::uint32_t quick_roll_down = 6, quick_roll_up = 7, spring_forward = 8, quick_roll_back = 9;
		// The dummy takes its input from its port, where Practice gives it. The menu calls it Movement.
		inline constexpr std::uint32_t controller = 10, highest = controller;
	} // namespace dummy_action
	// After First Hit guards follow-ups until half a second of neutral since the last contact.
	inline constexpr std::uint32_t guard_reset_frames = 30;
	// An unreadable neutral state releases guard after three seconds without contact.
	inline constexpr std::uint32_t guard_unread_frames = 180;

	// Menu order preserves the game's actions and groups the two variants with Guard All.
	struct dummy_action_choice
	{
		std::string_view name;
		std::uint32_t action = dummy_action::standing;
		guard_option guard = guard_option::game;
		std::string_view help{};
	};
	inline constexpr std::array<dummy_action_choice, 9> dummy_action_choices{{{"Standing", dummy_action::standing},
		{"Standing Guard", dummy_action::standing_guard},
		{"Crouching", dummy_action::crouching},
		{"Crouching Guard", dummy_action::crouching_guard},
		{"Guard All", dummy_action::guard_all},
		{"Guard After First Hit", dummy_action::guard_all, guard_option::after_first_hit,
			"Guards nothing until you land a hit, then guards everything until the dummy has been in neutral for half a second."},
		{"Random Guard", dummy_action::guard_all, guard_option::random, "Guards everything or nothing, chosen again after each hit or block."},
		{"Neutral Guard", dummy_action::neutral_guard},
		{"Movement", dummy_action::controller}}};

	// Guard variants apply only to Guard All.
	constexpr std::optional<std::uint32_t> dummy_action_option(std::uint32_t action, guard_option guard) noexcept
	{
		const auto wanted = action == dummy_action::guard_all ? guard : guard_option::game;
		for (std::uint32_t at = 0; at < dummy_action_choices.size(); ++at)
			if (dummy_action_choices[at].action == action && dummy_action_choices[at].guard == wanted)
				return at;
		return std::nullopt;
	}

	// Contact and post-frame neutral state from one executed frame; neutral is absent when unreadable.
	struct guard_frame
	{
		bool hit = false, blocked = false;
		std::optional<bool> neutral;
	};

	// Random draws once on entry and after each contact from caller-owned host state, never the game's RNG.
	struct guard_state
	{
		guard_option option = guard_option::game;
		bool guarding = true, drawn = false;
		std::uint32_t neutral_frames = 0, quiet_frames = 0;

		void choose(guard_option next) noexcept
		{
			option = next;
			restart();
		}
		// Restart and rewind begin a new exchange, including a fresh Random draw.
		void restart() noexcept
		{
			guarding = option != guard_option::after_first_hit;
			drawn = false;
			neutral_frames = quiet_frames = 0;
		}
		constexpr bool needs_neutral(const guard_frame& now) const noexcept
		{
			return option == guard_option::after_first_hit && guarding && !now.hit && !now.blocked;
		}
		constexpr bool lifted() const noexcept
		{
			return option == guard_option::after_first_hit ? !guarding : option == guard_option::random && drawn && !guarding;
		}
		template <class Draw>
		void frame(const guard_frame& now, Draw&& draw)
		{
			if (option == guard_option::random)
			{
				if (!drawn || now.hit || now.blocked)
				{
					guarding = (draw() >> 31) != 0;
					drawn = true;
				}
				return;
			}
			if (option != guard_option::after_first_hit)
				return;
			if (now.hit || (guarding && now.blocked))
			{
				guarding = true;
				neutral_frames = quiet_frames = 0;
				return;
			}
			if (!guarding)
				return;
			neutral_frames = now.neutral.value_or(false) ? neutral_frames + 1 : 0;
			++quiet_frames;
			if (neutral_frames >= guard_reset_frames || (!now.neutral && quiet_frames >= guard_unread_frames))
			{
				guarding = false;
				neutral_frames = quiet_frames = 0;
			}
		}
	};

	constexpr std::uint32_t guard_action(std::uint32_t chosen, const guard_state& state) noexcept
	{
		return chosen == dummy_action::guard_all && state.lifted() ? dummy_action::standing : chosen;
	}

	// Random supplies Off (0) or On (1) for the game's counter-hit setting on entry and after each contact.
	// The caller supplies host random words; value is absent before the first draw or when Random is disabled.
	struct counter_hit_draw
	{
		bool random = false;
		std::optional<bool> value;

		void choose(bool on) noexcept
		{
			random = on;
			value.reset();
		}
		void restart() noexcept
		{
			value.reset();
		}
		template <class Draw>
		void frame(const guard_frame& now, Draw&& draw)
		{
			if (random && (!value || now.hit || now.blocked))
				value = (draw() >> 31) != 0;
		}
	};
} // namespace pbd::practice
