#pragma once

// Where the game's window and the launcher's are on the screen, and how a lost one is brought back.
#ifdef _WIN32
#include "Emu/PBD/core/display/pbd_display_rate.h"
#include "Emu/PBD/core/display/pbd_game_host_policy.h"
#include "rpcs3qt/window_geometry.h"

#include <optional>
#include <string>

#include <windows.h>

namespace pbd::game_host
{
	struct visibility_observation
	{
		window_visibility state;
		HWND root = nullptr;
		RECT bounds{}, clipped{};
		HMONITOR monitor = nullptr;
		MONITORINFO screen{sizeof(screen)};
	};

	// `launcher_owner`: the launcher, for a game in its own window owned by it; the launcher in front counts as the game in front.
	visibility_observation observe_window_visibility(HWND window, HWND expected_root, HWND launcher_owner = nullptr);

	// The refresh rate of the monitor `window` is on. Empty when Windows does not say.
	std::optional<display_rate::sample> monitor_rate(HWND window);

	// Each display with the graphics adapter that drives it, as [DISPLAY1|primary|left,top,right,bottom|adapter] entries in
	// physical pixels. A game drawn by the adapter that drives its screen is presented differently from one drawn by another
	// adapter and copied across, so reports need both.
	std::string display_adapters();

	struct window_recovery
	{
		bool restored = false;
		bool positioned = false;
		bool foreground = false;
		gui::utils::window_geometry target{};
	};

	// Puts a window back where the player can see it (plan_window_repair): a minimized or hidden one is restored, to its
	// maximized or full screen state when it had one, and only one that no monitor shows is centred on the primary monitor.
	window_recovery recover_window_position(HWND root);

	// The hosted surface can shrink by a pixel during a refresh while the launcher stays full screen.
	// Keep the launcher's geometry and stacking order separate from the game's visibility verdict.
	struct launcher_visibility
	{
		RECT bounds{};
		bool taskbar_over = false;
		bool taskbar_known = false;

		std::string describe() const;
	};

	launcher_visibility observe_launcher_visibility(HWND launcher);
} // namespace pbd::game_host
#endif
