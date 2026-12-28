#pragma once

#include "Emu/PBD/core/display/pbd_settings_model.h"

#include <cstdint>
#include <string>

namespace pbd::test
{
	// The menu's settings as a Practice run starts with them: three sound outputs and two displays.
	inline settings_menu::model sample_model()
	{
		using namespace settings_menu;
		model m;
		m.practice = true;
		m.start.volume = 80;
		m.start.resolution = 100;
		m.start.fullscreen = true;
		m.start.vsync = false;
		m.start.audio_output = std::string(default_audio_output);
		m.start.display = "monitor:\\\\?\\DISPLAY#DEL4321#5&1&UID4353#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}";
		m.applied = m.start;
		m.current = m.start;
		m.audio_outputs = {{std::string(default_audio_output), std::string(default_audio_label)},
			{"{0.0.0.00000000}.{11111111-2222-3333-4444-555555555555}", "Headphones (USB Audio)"},
			{"{0.0.0.00000000}.{AAAAAAAA-2222-3333-4444-555555555555}", "Speakers (Realtek(R) Audio)"}};
		m.displays = {
			{m.start.display, "1: 2560 x 1440"}, {"monitor:\\\\?\\DISPLAY#GSM5B7F#5&2&UID4354#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}", "2: 1920 x 1080"}};
		return m;
	}

	inline std::uint32_t at(settings_menu::row r)
	{
		return static_cast<std::uint32_t>(r);
	}
} // namespace pbd::test
