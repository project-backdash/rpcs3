#pragma once

#include "Emu/PBD/core/display/pbd_settings_model.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// What the in-game Settings menu and the launcher tell each other: the settings that changed in this run, whether the menu is
// open, a request to end the run (docs/design/launcher-menus.md), and the choices made in the launcher meanwhile.
namespace pbd::settings_menu
{
	// The changes file: a launcher GameSettingsPatch with only what changed this session.
	std::string changes_json(const model& m);
	// The launcher can now read the model's changes: every later file holds the same settings.
	void note_changes_sent(model& m);
	// Where the changes go: the file the launcher names (PBD_GAME_SETTINGS_CHANGES), or in an online set, which names none,
	// game-settings-changes.json beside its stop file.
	std::optional<std::filesystem::path> changes_path();

	std::string menu_state_json(bool open, bool front);

	// What the leaving rows ask of the launcher (pbd-navigate-1): "launcher" opens its main
	// menu, "quit" closes Project Backdash. Empty for the rows that stay in the game.
	inline constexpr std::array<std::string_view, entry_count> entry_targets{"", "", "", "", "", "", "launcher", "quit"};
	// The navigate request for a top-level row; empty for the rows that stay in the game.
	std::string navigate_json(entry e);
	// Where a navigate request goes: only where the launcher names the file. Without one the menu has no top level, and Esc opens
	// Settings directly.
	std::optional<std::filesystem::path> navigate_path();

	// A leave chosen in the replay's own Options menu, answered as this menu's leave rows; false while this menu cannot open
	// and without a request file.
	bool request_leave(entry e);
	std::optional<entry> take_leave_request() noexcept;

	// The launcher's process ID as PBD_LAUNCHER_PID gives it (decimal digits only). Nothing for zero, for anything that is not a
	// process ID, and for 0xFFFFFFFF: that value is ASFW_ANY, which would let every process take the foreground, not the launcher.
	std::optional<std::uint32_t> parse_launcher_process_id(std::string_view text);
	// The launcher's process id, which the game window lets take the foreground; nothing without the launcher.
	std::optional<std::uint32_t> launcher_process_id();

	// The challenge list's choice in the settings the launcher started this run with (PBD_GAME_SETTINGS_JSON).
	std::string saved_online_strip(std::string_view text);
	match_indicators::choices saved_indicators(std::string_view text);
	// The existing game-control pipe publishes one choice and its revision together for the window thread.
	void set_launcher_strip(std::string_view choice, std::uint32_t revision);
	// Takes that choice into the menu once. True when there was a new one.
	bool refresh_launcher_strip(model& m);

	// A launcher choice is already saved. It becomes the new audio baseline so a later video edit cannot send an old volume back.
	void launcher_audio(model& m, int volume, bool muted, std::uint64_t revision = 0);
} // namespace pbd::settings_menu
