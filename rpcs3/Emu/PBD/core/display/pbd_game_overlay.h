#pragma once

#include "Emu/PBD/core/display/pbd_game_overlay_model.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::game_overlay
{
	struct command_stamp
	{
		using clock = std::chrono::steady_clock;
		std::filesystem::file_time_type written{};
		clock::time_point read_at{};
		bool valid = false;

		bool unchanged(std::filesystem::file_time_type current, clock::time_point now) const noexcept
		{
			return valid && current == written && now - read_at < std::chrono::milliseconds(64);
		}

		void remember(std::filesystem::file_time_type current, clock::time_point now, bool new_panel) noexcept
		{
			written = current;
			read_at = now;
			// The launcher may immediately replace a new panel within the same filesystem tick.
			valid = !new_panel;
		}
	};

	// A launcher panel, PBD-MENU-1 (docs/design/launcher-menus.md): one "key=value" line per field, text percent-encoded and
	// bounded. A line with an unknown key, a repeated singleton key or a value out of its bounds refuses the whole file.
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
	// Dismiss the native loading card without copying a panel or replacing a newer menu.
	void hide_selection();
	snapshot load();
	std::atomic<bool>& pointer_captured() noexcept;
	// The window asks to leave the panel through its Back answer; the session takes the request once.
	inline bool can_go_back(const snapshot& panel) noexcept
	{
		return panel.visible && !panel.practice && !panel.back.empty();
	}
	bool request_back();
	bool take_back(std::uint64_t generation);

	// Whether the launcher gave this game a folder for its panels.
	bool requested() noexcept;
} // namespace pbd::game_overlay
