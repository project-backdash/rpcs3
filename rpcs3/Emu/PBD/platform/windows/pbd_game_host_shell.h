#pragma once

#ifdef _WIN32
#include <windows.h>
#include <string_view>

namespace pbd::game_host
{
	// Where the hosted game draws. A game in the launcher window can move over it, and stays there; no other change happens.
	enum class window_mode
	{
		in_launcher,   // a child of the launcher's window
		over_launcher, // a top-level window the launcher owns and that follows it: windowed mode, or a missing picture
		separate       // a Steam launch's own top-level window, without an owner
	};

	constexpr bool raise_on_show(bool shown, bool owner_in_front, bool game_in_front, bool moving, bool dragging)
	{
		return shown && !owner_in_front && !game_in_front && !moving && !dragging;
	}

	// Windows replaces the second down with a double click. QWindow delivers both, in that order.
	constexpr UINT pointer_down(UINT message, bool settings = false)
	{
		// The first click may have dismissed a dropdown above a leave row.
		if (settings && message == WM_LBUTTONDBLCLK)
			return message;
		switch (message)
		{
		case WM_LBUTTONDBLCLK: return WM_LBUTTONDOWN;
		case WM_RBUTTONDBLCLK: return WM_RBUTTONDOWN;
		case WM_MBUTTONDBLCLK: return WM_MBUTTONDOWN;
		default: return message;
		}
	}

	constexpr bool qt_shell_required(const char* contract, const char* quiet)
	{
		return (contract && *contract) || (quiet && std::string_view(quiet) == "1");
	}

	constexpr DWORD qt_shell_ex_style(DWORD style)
	{
		return (style & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW;
	}

	// Owned render surfaces and the hidden input window never represent the app in the shell. Ownership alone can let
	// the shell choose the last active popup as the launcher's representative; the tool style excludes it explicitly.
	constexpr DWORD surface_ex_style(window_mode mode)
	{
		return mode == window_mode::separate ? WS_EX_APPWINDOW : WS_EX_TOOLWINDOW;
	}

	inline constexpr DWORD popup_style = WS_POPUP | WS_CLIPSIBLINGS;

	// Windows adds bits of its own (WS_EX_TOPMOST under a topmost launcher), so only the ones that make the popup are asked for.
	inline bool owned_popup(HWND launcher, HWND owner, DWORD style, DWORD extended)
	{
		constexpr DWORD wanted = surface_ex_style(window_mode::over_launcher);
		return launcher && owner == launcher && (style & (WS_POPUP | WS_CHILD)) == WS_POPUP && (extended & wanted) == wanted;
	}

	inline bool exclude_from_shell(HWND window)
	{
		SetLastError(0);
		const auto previous = SetWindowLongPtrW(window, GWL_EXSTYLE,
			qt_shell_ex_style(static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE))));
		return previous || !GetLastError();
	}

	inline bool launcher_window_exists(HWND window, DWORD pid)
	{
		DWORD actual = 0;
		return GetWindowThreadProcessId(window, &actual) && actual == pid;
	}
} // namespace pbd::game_host
#endif
