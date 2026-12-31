#pragma once

// The touchpad click of a PlayStation controller in Practice.

#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

namespace pbd::practice::controls
{
	inline bool touchpad_enabled() noexcept
	{
		const char* practice = pbd::configuration::current().find("PBD_PRACTICE_RESET");
		return practice && std::strcmp(practice, "1") == 0;
	}

	// What a touchpad click is in Practice, from PBD_TOUCHPAD_CLICK: SELECT, START, or split by halves on pads that
	// report a finger.
	enum class touchpad_mode : std::uint8_t
	{
		select,
		start,
		split
	};
	touchpad_mode parse_touchpad_mode(std::string_view text) noexcept;
	inline touchpad_mode configured_touchpad_mode() noexcept
	{
		const char* value = pbd::configuration::current().find("PBD_TOUCHPAD_CLICK");
		return parse_touchpad_mode(value ? std::string_view(value) : std::string_view());
	}

	// The click's button is fixed at click-down, so a drag cannot turn a Restart modifier into a pause request.
	struct touchpad_click
	{
		touchpad_mode mode = configured_touchpad_mode();
		bool down = false;
		bool placed = false; // the click-down report had a usable contact
		std::uint16_t held = 0;

		// A press already down on reconnect has no known click-down position. Wait for release.
		void reconnect() noexcept
		{
			down = true;
			held = 0;
			placed = false;
		}

		void release() noexcept
		{
			down = false;
			held = 0;
		}

		std::uint16_t update(bool clicked, std::optional<float> x, bool enabled) noexcept
		{
			if (!enabled || !clicked)
			{
				release();
				return 0;
			}
			if (!down)
			{
				down = true;
				placed = x && std::isfinite(*x) && *x >= 0.f && *x <= 1.f;
				held = mode == touchpad_mode::start || (mode == touchpad_mode::split && placed && *x >= .5f) ? pad_bits::start : pad_bits::select;
			}
			return held;
		}

		// What the click became, for the input log.
		const char* describe() const noexcept
		{
			return held == pad_bits::start ? "START" : mode != touchpad_mode::split || placed ? "SELECT" :
			                                                                                    "SELECT (no touch position)";
		}
	};
} // namespace pbd::practice::controls
