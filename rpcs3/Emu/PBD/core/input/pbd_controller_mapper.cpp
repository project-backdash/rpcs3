#include "Emu/PBD/core/input/pbd_controller_mapper.h"

#include <algorithm>
#include <cmath>

namespace pbd::controllers
{
	bool same_input(const binding& a, const binding& b)
	{
		return a.type == b.type && a.index == b.index && (a.type == binding::button || a.direction == b.direction);
	}

	bool pressed(const raw_state& raw, const binding& b)
	{
		if (b.type == binding::button)
			return b.index < raw.buttons.size() && raw.buttons[b.index];
		if (b.type == binding::hat)
			return b.index < raw.hats.size() && (raw.hats[b.index] & static_cast<unsigned>(b.direction)) == static_cast<unsigned>(b.direction);
		return b.index < raw.axes.size() && std::isfinite(raw.axes[b.index]) &&
		       (raw.axes[b.index] - b.rest) * static_cast<float>(b.direction) > .5f;
	}

	state map(state defaults, const raw_state& raw, const layout& overrides)
	{
		// A taught raw control has one job, even when SDL also maps it under its old name.
		for (unsigned i = 0; i < count; ++i)
			if (overrides[i])
			{
				defaults.buttons &= ~bit(i);
				if (pressed(raw, *overrides[i]))
					defaults.buttons |= bit(i);
			}
		return defaults;
	}

	void fold_left_stick(state& value)
	{
		if (value.sticks[0] < -.5f)
			value.buttons |= bit(left);
		if (value.sticks[0] > .5f)
			value.buttons |= bit(right);
		if (value.sticks[1] < -.5f)
			value.buttons |= bit(up);
		if (value.sticks[1] > .5f)
			value.buttons |= bit(down);
	}

	void mask_buttons(state& value, pad_bits::word mask)
	{
		if (!mask)
			return;
		for (unsigned i = 0; i < count; ++i)
			if (mask & ps3_bits[i])
				value.buttons &= ~bit(i);
		if (mask & (value.sticks[0] < 0 ? pad_bits::left : pad_bits::right))
			value.sticks[0] = 0;
		if (mask & (value.sticks[1] < 0 ? pad_bits::up : pad_bits::down))
			value.sticks[1] = 0;
	}

	movement_mode read_movement_mode(std::string_view value, bool legacy_enabled)
	{
		if (value == "dpad")
			return movement_mode::dpad;
		if (value == "analog")
			return movement_mode::analog;
		if (value == "both")
			return movement_mode::both;
		return legacy_enabled ? movement_mode::both : movement_mode::dpad;
	}

	state without_sticks(state value, bool left_stick_is_dpad)
	{
		if (left_stick_is_dpad)
			fold_left_stick(value);
		value.sticks = {};
		return value;
	}

	state movement_input(state value, movement_mode mode, bool left_stick_is_dpad, bool has_left_stick)
	{
		if (mode == movement_mode::dpad)
			return without_sticks(value, left_stick_is_dpad);
		if (mode == movement_mode::analog && has_left_stick)
			value.buttons &= ~(bit(up) | bit(down) | bit(left) | bit(right));
		return value;
	}

	movement_sample sample_movement(state value, movement_mode mode, bool left_stick_is_dpad, bool has_left_stick,
		const std::optional<binding>& up_binding)
	{
		const bool hud_up = (value.buttons & bit(up)) && (!up_binding || up_binding->type != binding::axis);
		return {movement_input(value, mode, left_stick_is_dpad, has_left_stick), hud_up};
	}

	std::string initial_owner(std::string_view launch_device, std::string_view last_used, std::string_view saved_pad)
	{
		if (!launch_device.empty())
			return std::string(launch_device);
		if (last_used == "keyboard" || last_used.starts_with("sdl3:"))
			return std::string(last_used);
		return saved_pad.starts_with("sdl3:") ? std::string(saved_pad) : "keyboard";
	}

	state selector::sample(std::span<const source> sources, bool focused, bool typing, std::string_view locked)
	{
		for (const auto& input : sources)
		{
			if (!input.value.connected)
				continue;
			const auto [entry, added] = m_history.try_emplace(input.id);
			auto& h = entry->second;
			if (h.present)
				continue;
			h.present = true;
			bool claim = !added && (input.value.buttons & ~h.buttons) != 0;
			h.buttons = input.value.buttons;
			// Controllers work without window focus. Keyboard input held across a focus change stays withheld until release.
			const bool focus_lost = input.keyboard && (!focused || !m_focused);
			h.withheld = added || focus_lost ? h.buttons : h.withheld & h.buttons;
			for (unsigned i = 0; i < h.moved.size(); ++i)
			{
				const bool held = h.moved[i];
				const float value = std::abs(input.value.sticks[i]);
				h.moved[i] = std::isfinite(value) && value > (held ? .20f : .35f);
				h.withheld_axes[i] = (added || focus_lost || h.withheld_axes[i]) && value > .20f;
				claim |= !added && h.moved[i] && !held;
			}
			if ((!input.keyboard || (focused && m_focused)) && claim && !(typing && input.keyboard) && locked.empty())
			{
				m_owner = input.id;
				++m_serial;
			}
		}
		for (auto it = m_history.begin(); it != m_history.end();)
		{
			if (it->second.present)
			{
				it->second.present = false;
				++it;
			}
			else
				it = m_history.erase(it);
		}
		m_focused = focused;
		if (!locked.empty())
			m_owner = locked;
		for (const auto& input : sources)
			if (input.id == m_owner && input.value.connected && !(typing && input.keyboard) && (focused || !input.keyboard))
			{
				auto value = input.value;
				const auto& h = m_history.at(m_owner);
				value.buttons &= ~h.withheld;
				for (unsigned i = 0; i < value.sticks.size(); ++i)
					if (h.withheld_axes[i])
						value.sticks[i] = 0.f;
				return value;
			}
		return {};
	}

	std::vector<source> without(std::span<const source> sources, std::string_view first)
	{
		std::vector<source> out;
		for (const auto& input : sources)
			if (input.id != first)
				out.push_back(input);
		return out;
	}

	std::uint16_t canonical(const state& value)
	{
		std::uint16_t word = 0;
		for (unsigned i = 0; i < count; ++i)
			if (value.buttons & bit(i))
				word |= ps3_bits[i];
		return word;
	}
} // namespace pbd::controllers
