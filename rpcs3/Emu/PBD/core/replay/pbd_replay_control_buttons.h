#pragma once

#include <cstdint>
#include <array>
#include <utility>

namespace pbd::replay_controls
{
	std::uint16_t keyboard_word() noexcept;
	struct playback_button_map
	{
		std::uint16_t select, start, slower, faster, step_forward, step_back, jump_forward, jump_back, take;
	};
	inline constexpr playback_button_map playback_buttons{0x0100, 0x0800, 0x0004, 0x0008, 0x2000, 0x8000, 0x0002, 0x0001, 0x0010};
	constexpr std::uint32_t taken_input_port(std::uint32_t side, std::uint32_t input_port) noexcept
	{
		return side >= 1 && side <= 2 ? (input_port >= 1 && input_port <= 2 ? input_port : side) : 0;
	}
	constexpr std::uint32_t take_side(const std::array<std::uint16_t, 2>& pads, std::uint32_t input_port,
		std::uint32_t preferred = 0) noexcept
	{
		if (preferred == 1 || preferred == 2)
			return preferred;
		return !input_port && (pads[1] & playback_buttons.take) && !(pads[0] & playback_buttons.take) ? 2 : 1;
	}
	constexpr std::uint32_t prompt_side(std::uint16_t held, std::uint16_t previous, std::uint32_t side) noexcept
	{
		if (held & playback_buttons.select)
			return side;
		const auto pressed = static_cast<std::uint16_t>(held & ~previous);
		const auto direction = pressed & (playback_buttons.step_back | playback_buttons.step_forward);
		return direction == playback_buttons.step_back ? 1 : direction == playback_buttons.step_forward ? 2 : side;
	}
	constexpr std::uint16_t taken_word(std::uint16_t game,
		const std::array<std::uint16_t, 2>& pads, std::uint32_t side) noexcept
	{
		return side >= 1 && side <= 2 && !(game & playback_buttons.select) ?
			static_cast<std::uint16_t>(game & pads[side - 1] & ~(playback_buttons.start | playback_buttons.select)) : 0;
	}
	// Foreground keys share the controllers' canonical word. Esc belongs to Settings; Triangle uses the player's keyboard map.
	// Both arrows move through menu rows. Up alone cycles the HUD during playback.
	inline constexpr std::uint16_t hud_button = 0x1000;
	// The Down arrow is D-pad Down, so it moves down through replay menus.
	inline constexpr std::uint16_t dpad_down = 0x4000;
	inline constexpr std::array<std::pair<int, std::uint16_t>, 10> playback_keyboard{{{0x0d, playback_buttons.start}, {0x20, playback_buttons.start}, {0x27, playback_buttons.step_forward},
		{0x25, playback_buttons.step_back}, {0xdd, playback_buttons.faster}, {0xdb, playback_buttons.slower},
		{0xbe, playback_buttons.jump_forward}, {0xbc, playback_buttons.jump_back}, {0x26, hud_button}, {0x28, dpad_down}}};
	enum class playback_command
	{
		none, leave, pause, step, slower, faster, skip_scene, take, retry, return_to_replay
	};
	constexpr playback_command attempt_command(std::uint16_t held, std::uint16_t previous) noexcept
	{
		constexpr std::uint16_t cross = 0x0040, circle = 0x0020;
		const auto pressed = static_cast<std::uint16_t>(held & ~previous);
		if (held & playback_buttons.select)
		{
			if ((held & (cross | circle)) == (cross | circle))
				return playback_command::none;
			if ((held & cross) && (pressed & (playback_buttons.select | cross)))
				return playback_command::retry;
			if ((held & circle) && (pressed & (playback_buttons.select | circle)))
				return playback_command::return_to_replay;
			return playback_command::none;
		}
		// A bare Back tap leaves on release, so holding the modifier can form either restore chord.
		if ((previous & playback_buttons.select) && !(previous & (cross | circle)))
			return playback_command::leave;
		return pressed & playback_buttons.start ? playback_command::pause : playback_command::none;
	}
	constexpr playback_command taken_command(std::uint16_t held, std::uint16_t previous) noexcept
	{
		const auto pressed = static_cast<std::uint16_t>(held & ~previous);
		if (pressed & playback_buttons.select)
			return playback_command::leave;
		return pressed & playback_buttons.start ? playback_command::pause : playback_command::none;
	}
	constexpr playback_command watch_command(std::uint16_t held, std::uint16_t previous,
		bool paused, bool fighting, bool can_skip_scene, bool takeover) noexcept
	{
		const auto pressed = static_cast<std::uint16_t>(held & ~previous);
		if (pressed & playback_buttons.select)
			return playback_command::leave;
		if (pressed & playback_buttons.start)
			return fighting ? playback_command::pause : can_skip_scene ? playback_command::skip_scene : playback_command::none;
		if (paused && (held & playback_buttons.step_forward))
			return playback_command::step;
		if (pressed & playback_buttons.slower)
			return playback_command::slower;
		if (pressed & playback_buttons.faster)
			return playback_command::faster;
		if (takeover && (pressed & playback_buttons.take))
			return playback_command::take;
		return playback_command::none; // Seeking uses the viewer's checkpoint controls.
	}
} // namespace pbd::replay_controls
