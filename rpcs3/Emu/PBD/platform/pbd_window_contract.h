#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::game_host
{
	enum class display_mode
	{
		windowed,
		borderless,
		fullscreen
	};

	// What the launcher asks of the game's window: the JSON object in PBD_GAME_HOST (docs/design/game-hosting.md). A field
	// the launcher leaves out has the value it has here, on Windows and on Linux.
	struct window_contract
	{
		std::uint64_t launcher_window = 0; // its window handle on Windows, 0 when none is named
		std::uint32_t launcher_pid = 0;
		std::uint32_t token = 0;
		display_mode display = display_mode::windowed;
		bool hosted = true;            // the launcher shows the game; otherwise the game keeps a window of its own
		std::string surface = "child"; // or "popup"; any other word comes from a newer launcher
		bool external_overlay = false;
		bool painted_return = false;
		std::string screen_check;
		std::string control_socket;
	};

	inline constexpr const char* contract_refused = "The PROJECT BACKDASH game window could not be opened. Restart the launcher.";

	// Nothing when the contract cannot be used. `own_pid`: the game's own process, which cannot be its launcher. Whether the
	// named window, process or socket exists is for the caller to find out.
	std::optional<window_contract> parse_window_contract(std::string_view text, std::uint32_t own_pid);
} // namespace pbd::game_host
