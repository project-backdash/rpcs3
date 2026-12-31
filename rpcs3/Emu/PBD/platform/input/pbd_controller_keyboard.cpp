#include "stdafx.h"
#include "Emu/PBD/platform/input/pbd_controller_keyboard.h"

#ifdef _WIN32
#include "Emu/PBD/platform/windows/pbd_raw_keyboard.h"
#include "Utilities/StrUtil.h"
#include <Windows.h>
#elif defined(__linux__)
#include "Emu/PBD/platform/linux/pbd_keyboard.h"
#endif

namespace pbd::platform
{
#ifdef _WIN32
	namespace
	{
		HKL foreground_layout()
		{
			return GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
		}

		int virtual_key(std::string_view key, HKL layout = nullptr)
		{
			// Key names are UTF-8, so a letter such as "Ç" is one character in two bytes. It is looked up in the layout of
			// the foreground window, the one the player types with.
			if (const std::wstring character = utf8_to_wchar(key); character.size() == 1)
			{
				const SHORT code = VkKeyScanExW(character.front(), layout ? layout : foreground_layout());
				return code == -1 ? 0 : code & 255;
			}
			static const std::map<std::string_view, int> codes{
				{"Up", VK_UP}, {"Down", VK_DOWN}, {"Left", VK_LEFT}, {"Right", VK_RIGHT}, {"Return", VK_RETURN}, {"Space", VK_SPACE},
				{"Backspace", VK_BACK}, {"Tab", VK_TAB}, {"Ins", VK_INSERT}, {"Del", VK_DELETE}, {"Home", VK_HOME}, {"End", VK_END},
				{"PgUp", VK_PRIOR}, {"PgDown", VK_NEXT}, {"Shift Left", VK_LSHIFT}, {"Shift Right", VK_RSHIFT}, {"Ctrl Left", VK_LCONTROL},
				{"Ctrl Right", VK_RCONTROL}, {"Alt Left", VK_LMENU}, {"Alt Right", VK_RMENU},
				{"Num++", VK_ADD}, {"Num+-", VK_SUBTRACT}, {"Num+*", VK_MULTIPLY}, {"Num+/", VK_DIVIDE}};
			if (key.size() == 5 && key.starts_with("Num+") && key.back() >= '0' && key.back() <= '9')
				return VK_NUMPAD0 + key.back() - '0';
			const auto found = codes.find(key);
			return found == codes.end() ? 0 : found->second;
		}
	} // namespace

	void controller_keyboard::resolve_keys(keyboard_bindings& keys, const saved_actions& saved)
	{
		const auto layout = foreground_layout();
		remove_key_aliases(keys, saved, [layout](std::string_view key) -> std::uint8_t
			{
				if (const unsigned scan = physical_key::scan(key))
					return static_cast<std::uint8_t>(MapVirtualKeyExW(physical_key::windows_scan(scan), MAPVK_VSC_TO_VK_EX, layout));
				return static_cast<std::uint8_t>(virtual_key(key, layout));
			});
	}
#endif

	controller_keyboard::controller_keyboard()
#ifdef _WIN32
		: m_sink(raw_keyboard::shared_sink())
#endif
	{
	}

	bool controller_keyboard::pressed([[maybe_unused]] std::string_view binding) const
	{
#ifdef _WIN32
		return m_sink->levels().pressed(binding, [](std::string_view name)
			{
				const int vk = virtual_key(name);
				return vk && (GetAsyncKeyState(vk) & 0x8000);
			});
#elif defined(__linux__)
		return linux_keyboard::pressed(binding);
#else
		return false;
#endif
	}

	bool controller_keyboard::menu_pressed() const noexcept
	{
#ifdef _WIN32
		return (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
#else
		return false;
#endif
	}

	bool controller_keyboard::up_arrow() noexcept
	{
#ifdef _WIN32
		return (GetAsyncKeyState(VK_UP) & 0x8000) != 0;
#elif defined(__linux__)
		return pbd::linux_keyboard::pressed("Up");
#else
		return false;
#endif
	}
} // namespace pbd::platform
