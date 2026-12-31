#pragma once

// What the presenter asks Windows about the window it draws to.
#ifdef _WIN32
#include "Utilities/StrFmt.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace pbd::present_window
{
	inline std::uintptr_t monitor(HWND window)
	{
		return reinterpret_cast<std::uintptr_t>(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST));
	}

	inline const char* dpi_awareness(DPI_AWARENESS_CONTEXT context)
	{
		if (!context)
			return "none";
		if (AreDpiAwarenessContextsEqual(context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
			return "per-monitor v2";
		switch (GetAwarenessFromDpiAwarenessContext(context))
		{
		case DPI_AWARENESS_PER_MONITOR_AWARE: return "per-monitor";
		case DPI_AWARENESS_SYSTEM_AWARE: return "system";
		case DPI_AWARENESS_UNAWARE: return "unaware";
		default: return "unknown";
		}
	}

	// For the log: the window's size in physical pixels, and the DPI awareness of the window and of the calling thread.
	inline std::string describe(HWND window)
	{
		RECT rect{};
		if (!GetClientRect(window, &rect))
			return "client rect unavailable";
		return fmt::format("visible %s, rect %dx%d, dpi %u, window awareness %s, making thread awareness %s", IsWindowVisible(window) ? "yes" : "no",
			rect.right - rect.left, rect.bottom - rect.top, GetDpiForWindow(window), dpi_awareness(GetWindowDpiAwarenessContext(window)),
			dpi_awareness(GetThreadDpiAwarenessContext()));
	}
} // namespace pbd::present_window
#endif
