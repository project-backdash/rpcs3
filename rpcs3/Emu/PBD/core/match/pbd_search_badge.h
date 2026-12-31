#pragma once

// Matchmaking search status during Practice. The launcher replaces search.pbd beside menu.pbd; the notice reader polls
// it and the session publishes a completed snapshot for the RSX overlay.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::search_badge
{
	inline constexpr std::size_t max_file_bytes = 256;

	enum class search_mode : std::uint8_t
	{
		quick,
		ranked
	};

	// A Ranked search for a fighter still placing: the rated sets it has done of the total that places it (1..10).
	struct placing
	{
		std::uint32_t done = 0, total = 0;
		bool operator==(const placing&) const = default;
	};

	struct search
	{
		std::uint64_t generation = 0;
		bool active = false;
		search_mode mode = search_mode::quick;
		std::uint64_t started_ms = 0; // when the search began, Unix ms on this PC's clock
		std::optional<placing> placement;
		bool operator==(const search&) const = default;
	};

	struct parse_result
	{
		std::optional<search> value;
		std::string error;
	};

	// PBD-SEARCH-1 badge text. Unknown or duplicate keys fail closed, so launcher and game versions cannot disagree
	// silently.
	parse_result parse(std::string_view text);

	parse_result read(const std::filesystem::path& path);

	// The time searched as m:ss; a clock set back reads 0:00, and the minutes stop at 99.
	std::string elapsed(std::uint64_t started_ms, std::uint64_t now_ms);

	// The search line's place on the 1280x720 canvas: in play under the right life bar, over the Practice pause menu
	// above its panel.
	struct place
	{
		float x = 0.f, centre = 0.f;
		bool right_aligned = false;
	};
	inline constexpr place placement(bool menu_open) noexcept
	{
		if (menu_open)
			return {56.f, 112.f - 22.f, false};
		return {1228.f, 135.f, true};
	}

	// Drawn while a search runs and no launcher panel is on screen: the match-found prompt takes its place. Practice's own pause
	// menu is not a launcher panel.
	inline constexpr bool shows(const search& value, bool launcher_panel) noexcept
	{
		return value.active && !launcher_panel;
	}

	void publish(const search& value);

	search load();

	// The session's reader. search.pbd is replaced by rename, which Windows refuses while the file is open, so it is read at most
	// four times a second. Recheck even an equal stamp once a second since two replacements can share it.
	// An older generation never replaces a newer one.
	struct reader
	{
		std::filesystem::path file;
		std::chrono::steady_clock::time_point next{}, recheck{};
		std::filesystem::file_time_type written{};
		bool written_valid = false;
		search shown{};
		std::string last_error, refusal;
	};

	// Returns a refusal the first time it happens, for the log; empty otherwise.
	std::string poll(reader& from, std::chrono::steady_clock::time_point now);
} // namespace pbd::search_badge
