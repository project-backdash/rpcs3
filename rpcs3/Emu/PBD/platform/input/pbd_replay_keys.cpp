#include "stdafx.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#ifdef _WIN32
#include <Windows.h>
#elif defined(__linux__)
#include "Emu/PBD/platform/linux/pbd_keyboard.h"
#endif

namespace
{
#ifdef _WIN32
	// The number Windows gives a key of pbd::replay_controls::playback_keyboard. The four signs are the keys that carry them
	// on a US keyboard, whatever the player's layout prints there.
	int key_number(std::string_view name)
	{
		constexpr std::array<std::pair<std::string_view, int>, 10> numbers{{{"Return", VK_RETURN}, {"Space", VK_SPACE}, {"Right", VK_RIGHT},
			{"Left", VK_LEFT}, {"Up", VK_UP}, {"Down", VK_DOWN}, {"]", VK_OEM_6}, {"[", VK_OEM_4}, {".", VK_OEM_PERIOD}, {",", VK_OEM_COMMA}}};
		const auto found = std::ranges::find(numbers, name, &std::pair<std::string_view, int>::first);
		return found == numbers.end() ? 0 : found->second;
	}
	bool down(int key)
	{
		return key && (GetAsyncKeyState(key) & 0x8000);
	}
	// The keys count while this process has the foreground or the keyboard focus (a game drawn in the launcher's window).
	bool focused()
	{
		DWORD foreground = 0, focus = 0;
		GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
		GUITHREADINFO info{};
		info.cbSize = sizeof(info);
		if (GetGUIThreadInfo(0, &info) && info.hwndFocus)
			GetWindowThreadProcessId(info.hwndFocus, &focus);
		return foreground == GetCurrentProcessId() || focus == GetCurrentProcessId();
	}
#elif defined(__linux__)
	int key_number(std::string_view name)
	{
		return pbd::linux_keyboard::code(name);
	}
	bool down(int key)
	{
		return pbd::linux_keyboard::pressed(key);
	}
	// The game window reports its keys and lets them all go when it loses the focus.
	bool focused()
	{
		return true;
	}
#else
	int key_number(std::string_view)
	{
		return 0;
	}
	bool down(int)
	{
		return false;
	}
	bool focused()
	{
		return false;
	}
#endif
} // namespace

// The replay keys of the focused game window (playback_keyboard) as one controller word.
std::uint16_t pbd::replay_controls::keyboard_word() noexcept
{
	if (pbd::controllers::read_display().active || !focused())
		return 0;
	static const auto keys = []
	{
		std::array<std::pair<int, std::uint16_t>, playback_keyboard.size()> numbered{};
		for (std::size_t i = 0; i < numbered.size(); ++i)
			numbered[i] = {key_number(playback_keyboard[i].first), playback_keyboard[i].second};
		return numbered;
	}();
	std::uint16_t word = 0;
	for (const auto& [key, button] : keys)
		if (down(key))
			word |= button;
	return word;
}
