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

	bool neutral(const raw_state& rest, const raw_state& now)
	{
		if (std::any_of(now.buttons.begin(), now.buttons.end(), [](bool down)
				{
					return down;
				}))
			return false;
		if (std::any_of(now.hats.begin(), now.hats.end(), [](unsigned hat)
				{
					return hat != 0;
				}))
			return false;
		for (unsigned i = 0; i < now.axes.size(); ++i)
			if (!std::isfinite(now.axes[i]) || std::abs(now.axes[i] - (i < rest.axes.size() ? rest.axes[i] : 0.f)) > .20f)
				return false;
		return true;
	}

	std::optional<binding> learn(const raw_state& rest, const raw_state& before, const raw_state& now)
	{
		for (unsigned i = 0; i < now.buttons.size(); ++i)
			if (now.buttons[i] && (i >= before.buttons.size() || !before.buttons[i]))
				return binding{binding::button, i};
		for (unsigned i = 0; i < now.hats.size(); ++i)
			if (now.hats[i] && (now.hats[i] & (now.hats[i] - 1)) == 0 && (i >= before.hats.size() || before.hats[i] != now.hats[i]))
				return binding{binding::hat, i, static_cast<int>(now.hats[i])};
		for (unsigned i = 0; i < now.axes.size(); ++i)
		{
			const float origin = i < rest.axes.size() ? rest.axes[i] : 0.f;
			const float value = now.axes[i] - origin;
			const float previous = i < before.axes.size() ? before.axes[i] - origin : 0.f;
			if (std::isfinite(value) && std::abs(value) > .6f && (std::abs(previous) <= .6f || value * previous < 0.f))
				return binding{binding::axis, i, value > 0.f ? 1 : -1, origin};
		}
		return {};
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
		std::map<std::string, history, std::less<>> next;
		for (const auto& input : sources)
		{
			if (!input.value.connected)
				continue;
			const auto old = m_history.find(input.id);
			history h;
			h.buttons = input.value.buttons;
			// Controllers work without window focus. Keyboard input held across a focus change stays withheld until release.
			const bool focus_lost = input.keyboard && (!focused || !m_focused);
			h.withheld = old == m_history.end() || focus_lost ? h.buttons : old->second.withheld & h.buttons;
			bool claim = old != m_history.end() && (h.buttons & ~old->second.buttons) != 0;
			for (unsigned i = 0; i < h.moved.size(); ++i)
			{
				const bool held = old != m_history.end() && old->second.moved[i];
				const float value = std::abs(input.value.sticks[i]);
				h.moved[i] = std::isfinite(value) && value > (held ? .20f : .35f);
				h.withheld_axes[i] = (old == m_history.end() || focus_lost || old->second.withheld_axes[i]) && value > .20f;
				claim |= old != m_history.end() && h.moved[i] && !held;
			}
			if ((!input.keyboard || (focused && m_focused)) && claim && !(typing && input.keyboard) && locked.empty())
			{
				m_owner = input.id;
				++m_serial;
			}
			next.emplace(input.id, h);
		}
		m_history = std::move(next);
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
