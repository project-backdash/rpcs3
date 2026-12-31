#pragma once

#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::controllers
{
	enum action : unsigned
	{
		cross,
		circle,
		square,
		triangle,
		l1,
		r1,
		l2,
		r2,
		select,
		start,
		l3,
		r3,
		home,
		touchpad,
		up,
		down,
		left,
		right,
		count
	};
	inline constexpr std::array<std::string_view, count> names{
		"cross", "circle", "square", "triangle", "l1", "r1", "l2", "r2", "select", "start", "l3", "r3", "home", "touchpad", "up", "down", "left", "right"};
	inline constexpr std::array<std::uint16_t, count> ps3_bits{pad_bits::cross, pad_bits::circle, pad_bits::square, pad_bits::triangle,
		pad_bits::l1, pad_bits::r1, pad_bits::l2, pad_bits::r2, pad_bits::select, pad_bits::start, pad_bits::l3, pad_bits::r3, 0, 0,
		pad_bits::up, pad_bits::down, pad_bits::left, pad_bits::right};
	inline constexpr std::uint32_t bit(unsigned a)
	{
		return 1u << a;
	}

	struct state
	{
		std::uint32_t buttons = 0;
		std::array<float, 4> sticks{};
		bool connected = true;
		bool operator==(const state&) const = default;
	};

	struct raw_state
	{
		std::vector<bool> buttons;
		std::vector<float> axes;
		std::vector<unsigned> hats;
	};

	// Saved keyboard bindings contribute their logical actions independently, including simultaneous keys.
	template <typename Pressed>
	state sample_keyboard(const std::array<std::vector<std::string>, count>& keys, Pressed pressed)
	{
		state value;
		for (unsigned i = 0; i < count; ++i)
			for (const auto& key : keys[i])
				if (pressed(key))
					value.buttons |= bit(i);
		return value;
	}

	struct binding
	{
		enum kind
		{
			button,
			axis,
			hat
		} type = button;
		unsigned index = 0;
		int direction = 1;
		float rest = 0.f;
		bool operator==(const binding&) const = default;
	};
	using layout = std::array<std::optional<binding>, count>;
	bool same_input(const binding& a, const binding& b);
	bool pressed(const raw_state& raw, const binding& b);
	state map(state defaults, const raw_state& raw, const layout& overrides);

	// The left stick also as the directions, so an analog stick moves the fighter and the menus.
	void fold_left_stick(state& value);

	// Remove menu buttons before mapping attacks. A masked stick direction must also stay out of the analog report.
	void mask_buttons(state& value, pad_bits::word mask);

	enum class movement_mode
	{
		both,
		dpad,
		analog
	};

	movement_mode read_movement_mode(std::string_view value, bool legacy_enabled = true);

	// A lever mapped as a left stick keeps digital directions when analog input is disabled.
	state without_sticks(state value, bool left_stick_is_dpad = false);

	// Filter before the left stick becomes directions. Missing analog hardware keeps the d-pad usable.
	// Both and analog retain the right stick for games that use it; dpad centres both sticks.
	state movement_input(state value, movement_mode mode, bool left_stick_is_dpad, bool has_left_stick);

	struct movement_sample
	{
		state game;
		bool hud_up;
	};

	// Only a digital Up counts for the HUD. Sample it before analog mode removes directions or a lever adds them.
	movement_sample sample_movement(state value, movement_mode mode, bool left_stick_is_dpad, bool has_left_stick,
		const std::optional<binding>& up_binding);

	struct source
	{
		std::string id;
		state value;
		bool keyboard = false;
	};

	// A launch knows the device just used; saved last-used state is the fallback, and the old saved pad is only a migration.
	std::string initial_owner(std::string_view launch_device, std::string_view last_used, std::string_view saved_pad);

	// The caller replaces one complete pad report while holding the pad lock. Releases never change ownership.
	class selector
	{
		struct history
		{
			std::uint32_t buttons = 0, withheld = 0;
			std::array<bool, 4> moved{}, withheld_axes{};
			bool present = false;
		};
		std::map<std::string, history, std::less<>> m_history;
		std::string m_owner;
		std::uint64_t m_serial = 0;
		bool m_focused = false;

	public:
		explicit selector(std::string initial = "keyboard") : m_owner(std::move(initial)) {}
		const std::string& owner() const
		{
			return m_owner;
		}
		std::uint64_t serial() const
		{
			return m_serial;
		}
		state sample(std::span<const source> sources, bool focused, bool typing, std::string_view locked = {});
	};

	// The devices a second local player picks from in offline play: every one but `first`, Player 1's device, so one
	// controller never plays both sides. A fresh press on one of them claims that player through its own selector.
	std::vector<source> without(std::span<const source> sources, std::string_view first);
	std::uint16_t canonical(const state& value);
} // namespace pbd::controllers
