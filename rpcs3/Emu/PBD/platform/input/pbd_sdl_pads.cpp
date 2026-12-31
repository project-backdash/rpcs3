#include "stdafx.h"
#include "Emu/PBD/platform/input/pbd_sdl_pads.h"

#ifdef HAVE_SDL3
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/match/pbd_versus_input.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Input/pbd_gamecontrollerdb.h"
#include "Input/sdl_instance.h"
#include "util/pbd_clips.h"
#include "Emu/PBD/core/display/pbd_clip_hud.h"

#include <QtCore/QCryptographicHash>
#include <memory>

namespace pbd::controllers
{
	namespace
	{
		constexpr std::array<SDL_GamepadButton, 16> sdl_buttons{
			SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
			SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_INVALID,
			SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
			SDL_GAMEPAD_BUTTON_GUIDE, SDL_GAMEPAD_BUTTON_TOUCHPAD, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN};

		// USB numbers of the makers whose controllers need a rule of their own.
		constexpr Uint16 valve = 0x28de, sony = 0x054c, razer = 0x1532, hori = 0x0f0d;

		std::string text(const char* value)
		{
			return value ? value : "";
		}
	} // namespace

	sdl_pads::sdl_pads(bool standalone) : m_standalone(standalone)
	{
		if (standalone)
		{
			SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
			SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
			// Match the game's SDL device backends, so GUIDs and raw bindings agree in both windows.
#ifdef _WIN32
			SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3_SIXAXIS_DRIVER, "1");
			SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_LG4FF, "0");
#else
			SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3, "1");
#endif
			m_ready = SDL_Init(SDL_INIT_GAMEPAD);
		}
		else
			m_ready = sdl_instance::get_instance().initialize();
		if (m_ready)
		{
			for (const auto block : gamecontrollerdb)
				if (auto io = SDL_IOFromConstMem(block.data(), block.size()))
					SDL_AddGamepadMappingsFromIO(io, true);
		}
	}

	sdl_pads::~sdl_pads()
	{
		for (const auto& [id, d] : m_devices)
			close(d);
		if (m_standalone && m_ready)
			SDL_Quit();
	}

	void sdl_pads::close(const device& d)
	{
		if (d.gamepad)
			SDL_CloseGamepad(d.gamepad);
		else if (d.joystick)
			SDL_CloseJoystick(d.joystick);
	}

	void sdl_pads::open(SDL_JoystickID instance)
	{
		device d;
		if (SDL_IsGamepad(instance))
			d.gamepad = SDL_OpenGamepad(instance);
		d.joystick = d.gamepad ? SDL_GetGamepadJoystick(d.gamepad) : SDL_OpenJoystick(instance);
		const auto release = [](device* pad)
		{
			close(*pad);
		};
		std::unique_ptr<device, decltype(release)> guard(&d, release);
		if (!d.joystick)
			return;
		identify(d, instance);
		d.family = "playstation";
		const auto maker = SDL_GetJoystickVendor(d.joystick);
		if (d.gamepad)
			describe_gamepad(d);
		else if (maker == sony || maker == razer || maker == hori)
			assume_sony_order(d);
		if (d.report.button_type.empty() && SDL_GetJoystickType(d.joystick) == SDL_JOYSTICK_TYPE_ARCADE_STICK)
			d.report.button_type = "arcade";
		if (m_devices.try_emplace(instance, std::move(d)).second)
			guard.release();
	}

	void sdl_pads::identify(device& d, SDL_JoystickID instance)
	{
		char guid[33]{};
		SDL_GUIDToString(SDL_GetJoystickGUID(d.joystick), guid, sizeof(guid));
		const std::string mode = SDL_GetJoystickConnectionState(d.joystick) == SDL_JOYSTICK_CONNECTION_WIRELESS ? "wireless" : "wired";
		d.report.key = "sdl3:" + std::string(guid) + ":" + std::to_string(SDL_GetJoystickVendor(d.joystick)) +
		               ":" + std::to_string(SDL_GetJoystickProduct(d.joystick)) + ":" + mode;
		// The type key saves mappings; the unit and device path keep identical pads separate.
		const auto unit = text(SDL_GetJoystickSerial(d.joystick));
		auto identity = unit + "|" + text(SDL_GetJoystickPath(d.joystick));
		if (identity == "|")
			identity = std::to_string(instance);
		const auto digest = QCryptographicHash::hash(QByteArray::fromStdString(identity), QCryptographicHash::Sha256);
		d.report.id = d.report.key + "@" + digest.toHex().left(16).toStdString();
		d.report.name = text(SDL_GetJoystickName(d.joystick));
		d.report.index = static_cast<int>(instance);
	}

	// Which glyphs the pad's buttons get, what it has, and the raw input behind each of its buttons.
	void sdl_pads::describe_gamepad(device& d)
	{
		switch (SDL_GetGamepadType(d.gamepad))
		{
		case SDL_GAMEPAD_TYPE_XBOX360:
		case SDL_GAMEPAD_TYPE_XBOXONE: d.family = "xbox"; break;
		case SDL_GAMEPAD_TYPE_PS3: d.report.button_type = "ps3"; break;
		case SDL_GAMEPAD_TYPE_PS4: d.report.button_type = "ps4"; break;
		case SDL_GAMEPAD_TYPE_PS5: d.report.button_type = "ps5"; break;
		default: break;
		}
		const auto label = SDL_GetGamepadButtonLabel(d.gamepad, SDL_GAMEPAD_BUTTON_SOUTH);
		if (label == SDL_GAMEPAD_BUTTON_LABEL_CROSS)
			d.family = "playstation";
		else if (label == SDL_GAMEPAD_BUTTON_LABEL_B)
			d.family = "switch";
		if (SDL_GetJoystickVendor(d.joystick) == valve)
			d.family = "steamdeck";
		d.misc1_button = SDL_GamepadHasButton(d.gamepad, SDL_GAMEPAD_BUTTON_MISC1);
		d.left_stick_is_dpad = !SDL_GamepadHasButton(d.gamepad, SDL_GAMEPAD_BUTTON_DPAD_UP) &&
		                       !SDL_GamepadHasButton(d.gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN) &&
		                       !SDL_GamepadHasButton(d.gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT) &&
		                       !SDL_GamepadHasButton(d.gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
		d.has_left_stick = SDL_GamepadHasAxis(d.gamepad, SDL_GAMEPAD_AXIS_LEFTX) ||
		                   SDL_GamepadHasAxis(d.gamepad, SDL_GAMEPAD_AXIS_LEFTY);
		read_gamepad_bindings(d);
	}

	// A pad of a PlayStation maker that SDL has no mapping for: its buttons are taken in the order of a DualShock 4's.
	void sdl_pads::assume_sony_order(device& d)
	{
		constexpr std::array<unsigned, 14> order{square, cross, circle, triangle, l1, r1, l2, r2, select, start, l3, r3, home, touchpad};
		for (unsigned i = 0; i < order.size(); ++i)
			d.defaults[order[i]] = binding{binding::button, i};
		d.defaults[up] = binding{binding::hat, 0, SDL_HAT_UP};
		d.defaults[down] = binding{binding::hat, 0, SDL_HAT_DOWN};
		d.defaults[left] = binding{binding::hat, 0, SDL_HAT_LEFT};
		d.defaults[right] = binding{binding::hat, 0, SDL_HAT_RIGHT};
	}

	void sdl_pads::read_gamepad_bindings(device& d)
	{
		int size = 0;
		if (auto bindings = SDL_GetGamepadBindings(d.gamepad, &size))
		{
			const std::unique_ptr<void, decltype(&SDL_free)> owner(bindings, &SDL_free);
			for (int i = 0; i < size; ++i)
			{
				const auto& b = *bindings[i];
				if (b.output_type == SDL_GAMEPAD_BINDTYPE_AXIS && b.input_type == SDL_GAMEPAD_BINDTYPE_AXIS)
				{
					const auto index = static_cast<unsigned>(b.output.axis.axis);
					const binding axis{binding::axis, static_cast<unsigned>(b.input.axis.axis), b.input.axis.axis_max > b.input.axis.axis_min ? 1 : -1};
					if (index < d.stick_bindings.size())
						d.stick_bindings[index] = axis;
					if (b.output.axis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER)
						d.defaults[l2] = axis;
					if (b.output.axis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)
						d.defaults[r2] = axis;
				}
				// Many arcade sticks and adapters press a trigger with a plain button.
				std::optional<unsigned> trigger;
				if (b.output_type == SDL_GAMEPAD_BINDTYPE_AXIS && b.input_type != SDL_GAMEPAD_BINDTYPE_AXIS)
				{
					if (b.output.axis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER)
						trigger = l2;
					if (b.output.axis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)
						trigger = r2;
				}
				if (b.output_type != SDL_GAMEPAD_BINDTYPE_BUTTON && !trigger)
					continue;
				std::optional<binding> input;
				if (b.input_type == SDL_GAMEPAD_BINDTYPE_BUTTON)
					input = binding{binding::button, static_cast<unsigned>(b.input.button)};
				if (b.input_type == SDL_GAMEPAD_BINDTYPE_HAT)
					input = binding{binding::hat, static_cast<unsigned>(b.input.hat.hat), b.input.hat.hat_mask};
				if (b.input_type == SDL_GAMEPAD_BINDTYPE_AXIS)
					input = binding{binding::axis, static_cast<unsigned>(b.input.axis.axis), b.input.axis.axis_max > b.input.axis.axis_min ? 1 : -1};
				// The clip button reads MISC1 from SDL, so it needs the input behind it to see a game button taught there.
				if (trigger)
				{
					if (input)
						d.defaults[*trigger] = *input;
					continue;
				}
				if (b.output.button == SDL_GAMEPAD_BUTTON_MISC1)
					d.misc1 = input;
				unsigned a = count;
				for (unsigned n = 0; n < sdl_buttons.size(); ++n)
					if (sdl_buttons[n] == b.output.button)
						a = n;
				if (b.output.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT)
					a = left;
				if (b.output.button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT)
					a = right;
				if (a != count && input)
					d.defaults[a] = *input;
			}
		}
	}

	void sdl_pads::read(const launcher_controls& launcher, bool versus, readings& out)
	{
		if (m_standalone)
			SDL_UpdateJoysticks();
		else
			sdl_instance::get_instance().pump_events();
		int size = 0;
		if (auto ids = SDL_GetJoysticks(&size))
		{
			const std::unique_ptr<void, decltype(&SDL_free)> owner(ids, &SDL_free);
			for (int i = 0; i < size; ++i)
				if (!m_devices.contains(ids[i]))
					open(ids[i]);
		}
		std::erase_if(m_devices, [](const auto& entry)
			{
				if (SDL_JoystickConnected(entry.second.joystick))
					return false;
				close(entry.second);
				return true;
			});
		for (auto& [id, d] : m_devices)
			read_device(d, launcher, versus, out);
	}

	void sdl_pads::read_device(device& d, const launcher_controls& launcher, bool versus, readings& out)
	{
		read_raw(d);
		state value = read_buttons(d);
		const bool changed = d.profile.refresh(launcher.revision(), d.defaults, [&]
			{
				return launcher.preferences(d.report.key, d.family);
			});
		const auto& saved = d.profile.saved;
		if (changed)
		{
			d.report.family = saved.family;
			d.report.prompts = d.profile.prompts;
		}
		if (changed || d.clip_versus != versus)
		{
			d.clip_versus = versus;
			const bool available = d.misc1_button && clips::misc1_free(saved.taught, d.misc1);
			d.report.clip_name = clips::prompt_name(saved.clip, {d.family, available}, d.defaults, saved.taught, versus);
		}
		apply_taught_layout(d, value);
		// The launcher's own menus keep the sticks, and none of the buttons has a job there.
		if (!m_standalone)
		{
			apply_movement(d, launcher.movement(), value, out);
			const bool available = clips::hud::available();
			open_menu(d, versus, value, available);
			if (available)
				save_clip(d, versus, value);
			else
				d.clip = {};
		}
		if (versus)
			value = pbd::versus::input::home_as_start(value);
		click_touchpad(d, value);
		d.report.value = value;
		out.pads.emplace_back(d.report);
		out.sources.push_back({d.report.id, value});
	}

	// Every button, axis and hat under its own number, before any mapping.
	void sdl_pads::read_raw(device& d)
	{
		auto& raw = d.report.raw;
		raw.buttons.clear();
		raw.axes.clear();
		raw.hats.clear();
		for (int i = 0; i < std::min(128, SDL_GetNumJoystickButtons(d.joystick)); ++i)
			raw.buttons.push_back(SDL_GetJoystickButton(d.joystick, i));
		for (int i = 0; i < std::min(64, SDL_GetNumJoystickAxes(d.joystick)); ++i)
			raw.axes.push_back(SDL_GetJoystickAxis(d.joystick, i) / 32767.f);
		for (int i = 0; i < std::min(16, SDL_GetNumJoystickHats(d.joystick)); ++i)
			raw.hats.push_back(SDL_GetJoystickHat(d.joystick, i));
	}

	// The buttons and sticks as SDL maps them, or by their usual order on a pad it does not know.
	state sdl_pads::read_buttons(const device& d)
	{
		state value;
		if (!d.gamepad)
			return map(value, d.report.raw, d.defaults);
		for (unsigned i = 0; i < sdl_buttons.size(); ++i)
			if (sdl_buttons[i] != SDL_GAMEPAD_BUTTON_INVALID && SDL_GetGamepadButton(d.gamepad, sdl_buttons[i]))
				value.buttons |= bit(i);
		if (SDL_GetGamepadButton(d.gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT))
			value.buttons |= bit(left);
		if (SDL_GetGamepadButton(d.gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT))
			value.buttons |= bit(right);
		if (SDL_GetGamepadAxis(d.gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 8192)
			value.buttons |= bit(l2);
		if (SDL_GetGamepadAxis(d.gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8192)
			value.buttons |= bit(r2);
		for (unsigned i = 0; i < value.sticks.size(); ++i)
			value.sticks[i] = SDL_GetGamepadAxis(d.gamepad, static_cast<SDL_GamepadAxis>(i)) / 32767.f;
		return value;
	}

	// The buttons the player taught: a taught input does its new job alone, and a taught axis steers as it moves.
	void sdl_pads::apply_taught_layout(const device& d, state& value)
	{
		const auto& raw = d.report.raw;
		const auto& overrides = d.profile.saved.taught;
		for (unsigned i = 0; i < count; ++i)
			if (d.defaults[i])
				for (const auto& assigned : overrides)
					if (assigned && same_input(*assigned, *d.defaults[i]))
						value.buttons &= ~bit(i);
		for (unsigned i = 0; i < d.stick_bindings.size(); ++i)
			if (d.stick_bindings[i])
				for (const auto& assigned : overrides)
					if (assigned && assigned->type == binding::axis && assigned->index == d.stick_bindings[i]->index)
						value.sticks[i] = 0.f;
		value = map(value, raw, overrides);
		const bool in_practice = practice::requested();
		taught_sticks(value, raw, overrides, in_practice);
		if (in_practice)
			practice_stick_click(value, d.defaults, overrides);
	}

	// Applies the player's choice of stick or d-pad, and takes the HUD button from the digital Up before that.
	void sdl_pads::apply_movement(device& d, movement_mode movement, state& value, readings& out)
	{
		const auto& taught_up = d.profile.saved.taught[up];
		const auto sample = sample_movement(value, movement, d.left_stick_is_dpad, d.has_left_stick, taught_up ? taught_up : d.defaults[up]);
		value = sample.game;
		// As with the port selector, ignore a button already held when the device connected.
		if (!sample.hud_up)
			d.hud_released = true;
		else if (d.hud_released)
			out.dpad |= ps3_bits[up];
	}

	// The pad's PS / Home / Guide button opens the game's menu on its press, unless Clips was given that button.
	void sdl_pads::open_menu(device& d, bool versus, const state& value, bool available)
	{
		const bool pressed = (value.buttons & bit(home)) != 0;
		const auto& saved = d.profile.saved;
		if (pressed && !d.home_down && clips::home_opens_menu(saved.clip, d.defaults, saved.taught, versus, available))
			settings_menu::request_top_open();
		d.home_down = pressed;
	}

	void sdl_pads::save_clip(device& d, bool versus, const state& value)
	{
		const auto& saved = d.profile.saved;
		const bool misc1 = d.gamepad && SDL_GetGamepadButton(d.gamepad, SDL_GAMEPAD_BUTTON_MISC1);
		const bool pressed = clips::pressed(saved.clip, {d.report.raw, d.defaults, saved.taught, value.buttons, misc1, versus, d.misc1});
		const auto action = d.clip.update(pressed, SDL_GetTicks());
		if (action == clips::action::save)
			clips::request_save();
		if (action == clips::action::record)
			clips::request_record();
	}

	// A click of the touchpad is Select or Start, by the player's choice and where the finger lies.
	void sdl_pads::click_touchpad(device& d, state& value)
	{
		d.click.mode = d.profile.saved.touch;
		bool finger = false;
		float x = 0.f, y = 0.f, pressure = 0.f;
		if (d.gamepad)
			SDL_GetGamepadTouchpadFinger(d.gamepad, 0, 0, &finger, &x, &y, &pressure);
		const bool clicked = (value.buttons & bit(touchpad)) != 0;
		// Some arcade sticks report one button as Select and as the click: the click alone then says which it is, or
		// holding it could count as Select and Start together.
		d.profile.remove_shared_click(d.defaults, value);
		const auto touch = d.click.update(clicked, finger ? std::optional<float>(x) : std::nullopt, true);
		if (touch & pad_bits::select)
			value.buttons |= bit(select);
		if (touch & pad_bits::start)
			value.buttons |= bit(start);
	}
} // namespace pbd::controllers
#endif
