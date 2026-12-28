#pragma once

// The Ranked notice pictures, read from the folder PBD_NOTICE_ART names, which the launcher fills at setup. A missing
// or invalid picture falls back to lettering alone.

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::notice_art
{
	using u32 = std::uint32_t;
	using bytes = std::shared_ptr<const std::vector<std::uint8_t>>;

	// version.txt must hold this line: the launcher's token for the recipe that made the pictures. A folder of another recipe
	// is not read.
	inline constexpr std::string_view recipe_version = "pbd-notice-art-2";

	// The pictures, each at the size the overlays draw 1:1 at 1080p (2x for the plate and the lamps).
	enum class picture : u32
	{
		placement_stone,
		placement_match,
		new_challenger,
		select_flames,
		// lamps-<total>-<lit>[-flash], for a total of 4 or 5 sets: lit 0..total, and 1..total with the flash.
		lamps_first
	};
	inline constexpr u32 single_count = static_cast<u32>(picture::lamps_first);
	// 5 lamps: lit 0..5 (6) and flashed 1..5 (5); 4 lamps: lit 0..4 (5) and flashed 1..4 (4).
	inline constexpr u32 lamp_count = 6 + 5 + 5 + 4, picture_count = single_count + lamp_count;

	struct entry
	{
		std::string name;
		u32 width = 0, height = 0;
		bool rgb = false; // the backdrop has no alpha
	};

	// The lamp picture for `total` lamps with `lit` lit and an optional flash; none for impossible combinations.
	inline std::optional<u32> lamps(u32 total, u32 lit, bool flash) noexcept
	{
		if ((total != 4 && total != 5) || lit > total || (flash && !lit))
			return std::nullopt;
		const u32 base = single_count + (total == 5 ? 0u : 11u);
		return base + (flash ? total + lit : lit);
	}

	const std::array<entry, picture_count>& entries();

	// One picture's bytes from `directory`: a regular file (not a link) of at most 4 MiB inside the folder, whose header names
	// the picture's size. Null for anything else.
	bytes read_picture(const std::filesystem::path& directory, u32 id);

	// Every picture of the folder; all null when the folder is not this recipe's.
	struct folder
	{
		std::array<bytes, picture_count> pictures{};
		bool recipe = false; // version.txt matched
		u32 found = 0;
	};
	folder read_folder(const std::filesystem::path& directory);

	// PBD_NOTICE_ART: the launcher's folder of notice pictures; empty when it names none.
	inline std::filesystem::path directory()
	{
		return pbd::configuration::current().path("PBD_NOTICE_ART");
	}

	// Takes from `read` the pictures `held` lacks; whether it took any. A picture already held is kept.
	bool take_missing(folder& held, const folder& read) noexcept;

	// The process's pictures. A held game can start before the launcher fills the folder, so missing pictures are
	// looked for again.

	// Reads the folder the first time it is called; returns what it read then (for the log), or nothing on later calls.
	std::optional<folder> load();
	// Looks again, at most every ten seconds, for pictures still missing. Returns the folder when this look found more.
	std::optional<folder> retry(std::chrono::steady_clock::time_point now);
	bytes get(u32 id);
	bytes get(picture id);
	bytes rank_badge(u32 rank);
} // namespace pbd::notice_art
