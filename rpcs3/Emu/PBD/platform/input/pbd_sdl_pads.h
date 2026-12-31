#pragma once

#include "Emu/PBD/platform/input/pbd_controller_stream.h"

#include <cstdint>
#include <vector>

namespace pbd::controllers
{
	// What one poll read from the controllers.
	struct readings
	{
		pad_list pads;
		// The same controllers, and the keyboard, as input for the players.
		std::vector<source> sources;
		// The HUD button: digital Up of every controller, whoever plays with it, and what the keyboard holds when it plays.
		std::uint16_t dpad = 0;

		void clear()
		{
			pads.clear();
			sources.clear();
			dpad = 0;
		}
	};
} // namespace pbd::controllers

#ifdef HAVE_SDL3
#include "Emu/PBD/core/display/pbd_clip_button.h"
#include "Emu/PBD/core/practice/pbd_practice_touchpad.h"
#include "Emu/PBD/platform/input/pbd_launcher_controls.h"

#include <SDL3/SDL.h>

#include <map>

namespace pbd::controllers
{
	// The controllers SDL finds on this PC, each read as the player set it up. The game and the launcher's stream use the same
	// class; the stream (`standalone`) shows the buttons without doing any of their jobs.
	class sdl_pads
	{
		struct device
		{
			SDL_Joystick* joystick = nullptr;
			SDL_Gamepad* gamepad = nullptr;
			pad_report report;
			std::string family;
			layout defaults;
			controller_profile profile;
			std::optional<binding> misc1;
			std::array<std::optional<binding>, 4> stick_bindings;
			practice::controls::touchpad_click click;
			clips::gesture clip;
			// A button held as the pad connects, like the one that switches it on, is no press.
			bool home_down = true;
			bool hud_released = false;
			// SDL maps no d-pad for this pad, so its lever or d-pad arrives as the left stick (many arcade sticks and retro pads).
			bool left_stick_is_dpad = false;
			bool has_left_stick = false;
			// The pad has the button SDL calls MISC1 (pbd::clips::prompt_name), which can save clips.
			bool misc1_button = false;
			// report.clip_name is the one for offline Versus, where some buttons do not save clips.
			bool clip_versus = false;
		};
		std::map<SDL_JoystickID, device> m_devices;
		const bool m_standalone;
		bool m_ready = false;

		void open(SDL_JoystickID instance);
		static void close(const device& d);
		static void identify(device& d, SDL_JoystickID instance);
		static void describe_gamepad(device& d);
		static void read_gamepad_bindings(device& d);
		static void assume_sony_order(device& d);

		void read_device(device& d, const launcher_controls& launcher, bool versus, readings& out);
		static void read_raw(device& d);
		static state read_buttons(const device& d);
		static void apply_taught_layout(const device& d, state& value);
		static void apply_movement(device& d, movement_mode movement, state& value, readings& out);
		static void open_menu(device& d, bool versus, const state& value, bool available);
		static void save_clip(device& d, bool versus, const state& value);
		static void click_touchpad(device& d, state& value);

	public:
		explicit sdl_pads(bool standalone);
		~sdl_pads();
		sdl_pads(const sdl_pads&) = delete;
		sdl_pads& operator=(const sdl_pads&) = delete;

		bool ready() const
		{
			return m_ready;
		}
		// Adds every connected controller to `out`. `versus`: offline Versus is running, where Home is Start.
		void read(const launcher_controls& launcher, bool versus, readings& out);
	};
} // namespace pbd::controllers
#endif
