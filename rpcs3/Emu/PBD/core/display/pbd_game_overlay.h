#pragma once

#include "Emu/PBD/core/display/pbd_game_overlay_model.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::game_overlay
{
	// A launcher panel, PBD-MENU-1 (docs/design/launcher-menus.md): one "key=value" line per field, text percent-encoded and
	// bounded. A line with an unknown key, a repeated key or a value out of its bounds refuses the whole file.
	parse_result parse(std::string_view text);
	parse_result read(const std::filesystem::path& path);

	// Read <directory>/rank_NN.png on the update thread; rendering receives only the bytes. Missing or oversized files,
	// bad PNG signatures and non-absolute directories leave the panel with its rank text alone.
	std::shared_ptr<const std::vector<std::uint8_t>> read_rank_badge(const std::filesystem::path& directory, std::uint32_t rank);

	// PBD_RANK_BADGES: the launcher's folder of rank badges (<profile>/rank-badges); empty when it names none.
	std::filesystem::path rank_badge_directory();

	// PBD_RANK_NAMES: the launcher's rank names in index order, joined with '|'. A list with more names than the game has
	// ranks, or with a name that is empty, longer than 24 bytes or not printable ASCII, reads as no names.
	std::vector<std::string> parse_rank_names(std::string_view list);

	// The name the launcher gave a rank index in PBD_RANK_NAMES; empty when it gave none.
	std::string_view rank_name(std::uint32_t rank);

	// Writes the player's answers to a panel as PBD-EVENT-1 files.
	class event_writer
	{
		std::uint64_t serial = 0;

	public:
		bool publish(const std::filesystem::path& directory, const snapshot& panel, std::string_view action);
	};

	// The panel on screen. The session publishes it from the owner thread; the renderer and the window's input on the Qt main
	// thread read it, and the window marks a pointer press the overlay owns.
	void publish(const snapshot& value);
	snapshot load();
	std::atomic<bool>& pointer_captured() noexcept;
	// The window asks to leave the panel through its Back answer; the session takes the request once.
	bool request_back();
	bool take_back(std::uint64_t generation);

	// Whether the launcher gave this game a folder for its panels.
	bool requested() noexcept;
} // namespace pbd::game_overlay
