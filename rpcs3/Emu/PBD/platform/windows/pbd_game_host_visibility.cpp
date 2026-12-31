#ifdef _WIN32
#include "Emu/PBD/platform/windows/pbd_game_host_visibility.h"

#include <string_view>

#include <dwmapi.h>

namespace pbd::game_host
{
	namespace
	{
		bool client_screen_rect(HWND window, RECT& bounds)
		{
			POINT origin{};
			if (!GetClientRect(window, &bounds) || !ClientToScreen(window, &origin))
				return false;
			OffsetRect(&bounds, origin.x, origin.y);
			return true;
		}
	} // namespace

	visibility_observation observe_window_visibility(HWND window, HWND expected_root, HWND launcher_owner)
	{
		visibility_observation result;
		DWORD owner = 0;
		GetWindowThreadProcessId(window, &owner);
		result.root = GetAncestor(window, GA_ROOT);
		result.state.exists = window && IsWindow(window) && owner == GetCurrentProcessId() && expected_root && result.root == expected_root;
		if (!result.state.exists)
			return result;

		result.state.visible = IsWindowVisible(window) != FALSE;
		GetWindowRect(window, &result.bounds);
		bool clipped = client_screen_rect(window, result.clipped);
		for (HWND ancestor = window; ancestor; ancestor = GetParent(ancestor))
		{
			result.state.minimized = result.state.minimized || IsIconic(ancestor);
			if (ancestor != window)
			{
				RECT client{};
				clipped = clipped && client_screen_rect(ancestor, client) && IntersectRect(&result.clipped, &result.clipped, &client);
			}
			if (ancestor == result.root)
				break;
		}
		if (clipped && !IsRectEmpty(&result.clipped))
			result.monitor = MonitorFromRect(&result.clipped, MONITOR_DEFAULTTONULL);
		result.state.on_screen = result.monitor && GetMonitorInfoW(result.monitor, &result.screen);
		const auto foreground = GetForegroundWindow();
		const auto foreground_root = foreground ? GetAncestor(foreground, GA_ROOT) : nullptr;
		result.state.foreground = foreground_root && (foreground_root == result.root || foreground_root == launcher_owner);

		// An unknown cloak state never verifies visibility.
		using get_attribute = HRESULT(WINAPI*)(HWND, DWORD, PVOID, DWORD);
		static const auto query = []() -> get_attribute
		{
			const auto module = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
			return module ? reinterpret_cast<get_attribute>(GetProcAddress(module, "DwmGetWindowAttribute")) : nullptr;
		}();
		DWORD cloaked = 0;
		result.state.cloak_known = query && SUCCEEDED(query(result.root, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)));
		result.state.cloaked = cloaked != 0;
		return result;
	}

	std::optional<display_rate::sample> monitor_rate(HWND window)
	{
		MONITORINFOEXW monitor{};
		monitor.cbSize = sizeof(monitor);
		DEVMODEW mode{};
		mode.dmSize = sizeof(mode);
		if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), reinterpret_cast<MONITORINFO*>(&monitor)) ||
			!EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) || mode.dmDisplayFrequency <= 1)
			return {};
		return display_rate::sample{static_cast<double>(mode.dmDisplayFrequency),
			"Windows EnumDisplaySettingsW, render-window monitor " + printable_ascii(monitor.szDevice) + " (last successful query)"};
	}

	std::string display_adapters()
	{
		std::string text;
		const auto each = [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL
		{
			MONITORINFOEXW info{};
			info.cbSize = sizeof(info);
			if (!GetMonitorInfoW(monitor, &info))
				return TRUE;
			std::wstring adapter;
			DISPLAY_DEVICEW device{};
			device.cb = sizeof(device);
			for (DWORD index = 0; EnumDisplayDevicesW(nullptr, index, &device, 0); ++index, device.cb = sizeof(device))
			{
				if (std::wstring_view(device.DeviceName) == info.szDevice)
				{
					adapter = device.DeviceString;
					break;
				}
			}
			std::wstring_view name(info.szDevice);
			if (name.starts_with(L"\\\\.\\"))
				name.remove_prefix(4);
			const auto& r = info.rcMonitor;
			auto& out = *reinterpret_cast<std::string*>(data);
			out += (out.empty() ? "[" : " [") + printable_ascii(name) + '|' + ((info.dwFlags & MONITORINFOF_PRIMARY) ? "primary" : "") + '|' +
			       std::to_string(r.left) + ',' + std::to_string(r.top) + ',' + std::to_string(r.right) + ',' + std::to_string(r.bottom) +
			       '|' + printable_ascii(adapter) + ']';
			return TRUE;
		};
		EnumDisplayMonitors(nullptr, nullptr, each, reinterpret_cast<LPARAM>(&text));
		return text;
	}

	window_recovery recover_window_position(HWND root)
	{
		window_recovery result;
		MONITORINFO monitor{sizeof(monitor)};
		RECT bounds{};
		if (!IsWindow(root) || !GetWindowRect(root, &bounds) ||
			!GetMonitorInfoW(MonitorFromPoint(POINT{}, MONITOR_DEFAULTTOPRIMARY), &monitor))
			return result;
		const bool minimized = IsIconic(root) != FALSE;
		bool maximized = IsZoomed(root) != FALSE;
		if (minimized)
		{
			WINDOWPLACEMENT placement{sizeof(placement)};
			if (GetWindowPlacement(root, &placement))
			{
				bounds = placement.rcNormalPosition;
				maximized = (placement.flags & WPF_RESTORETOMAXIMIZED) != 0;
			}
		}
		MONITORINFO own{sizeof(own)};
		const auto shown_on = MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL);
		const bool full_screen = shown_on && GetMonitorInfoW(shown_on, &own) && EqualRect(&bounds, &own.rcMonitor);
		const auto plan = plan_window_repair(minimized, !IsWindowVisible(root), shown_on != nullptr, maximized, full_screen);
		const gui::utils::window_geometry work{monitor.rcWork.left, monitor.rcWork.top,
			monitor.rcWork.right - monitor.rcWork.left, monitor.rcWork.bottom - monitor.rcWork.top};
		result.target = plan.reposition ?
		                    gui::utils::centered_window_geometry(work, work, bounds.right - bounds.left, bounds.bottom - bounds.top) :
		                    gui::utils::window_geometry{bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top};
		// The launcher may be on a different thread. Never wait for its message loop during recovery.
		if (plan.restore)
		{
			if (GetWindowThreadProcessId(root, nullptr) == GetCurrentThreadId())
			{
				ShowWindow(root, SW_RESTORE);
				result.restored = true;
			}
			else
				result.restored = ShowWindowAsync(root, SW_RESTORE) != FALSE;
		}
		if (plan.reposition)
			result.positioned = SetWindowPos(root, HWND_NOTOPMOST, result.target.x, result.target.y,
									result.target.width, result.target.height, SWP_ASYNCWINDOWPOS | SWP_SHOWWINDOW | SWP_NOACTIVATE) != FALSE;
		result.foreground = SetForegroundWindow(root) != FALSE;
		return result;
	}

	std::string launcher_visibility::describe() const
	{
		return "launcherRect=" + std::to_string(bounds.left) + ',' + std::to_string(bounds.top) + ',' +
		       std::to_string(bounds.right) + ',' + std::to_string(bounds.bottom) + (taskbar_over ? " taskbar=over" : taskbar_known ? " taskbar=under" :
																																	  " taskbar=unknown");
	}

	launcher_visibility observe_launcher_visibility(HWND launcher)
	{
		launcher_visibility result;
		if (!launcher || !GetWindowRect(launcher, &result.bounds))
			return result;
		const auto monitor = MonitorFromWindow(launcher, MONITOR_DEFAULTTONULL);
		if (!monitor)
			return result;

		// Only a taskbar on this monitor proves the order. Continue past the launcher to distinguish behind from unknown.
		struct search
		{
			HWND launcher;
			HMONITOR monitor;
			bool found = false, passed_launcher = false, known = false;
		} order{launcher, monitor};
		EnumWindows([](HWND window, LPARAM data) -> BOOL
			{
				auto& current = *reinterpret_cast<search*>(data);
				if (window == current.launcher)
				{
					current.passed_launcher = true;
					return TRUE;
				}
				wchar_t name[32]{};
				if (GetClassNameW(window, name, 32) && (std::wstring_view(name) == L"Shell_TrayWnd" || std::wstring_view(name) == L"Shell_SecondaryTrayWnd") &&
					MonitorFromWindow(window, MONITOR_DEFAULTTONULL) == current.monitor)
				{
					current.known = true;
					current.found = !current.passed_launcher;
					return FALSE;
				}
				return TRUE;
			},
			reinterpret_cast<LPARAM>(&order));
		result.taskbar_over = order.found;
		result.taskbar_known = order.known;
		return result;
	}
} // namespace pbd::game_host
#endif
