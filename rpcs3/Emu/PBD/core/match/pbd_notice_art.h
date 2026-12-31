#pragma once

// The Ranked notice pictures, read from the folder PBD_NOTICE_ART names, which the launcher fills at setup. A missing
// or invalid picture falls back to lettering alone.

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/match/pbd_search_badge.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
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
		match_font, // optional local font 3 masks, no substitute lettering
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
	folder read_folder(const std::filesystem::path& directory, folder held = {});

	// One reader for setup and later requests. It owns its files and cache until its last read returns.
	class cache
	{
		struct state;
		std::shared_ptr<state> data;

	public:
		using reader = std::function<bytes(u32)>;
		cache();
		cache(const cache&) = delete;
		~cache();
		void start(std::filesystem::path pictures, std::filesystem::path badges, reader source = {}, bool search = false);
		// Only the calling session publishes a completed search read. Never wait for a file here.
		std::string poll_search(const std::shared_ptr<search_badge::reader>& from, std::chrono::steady_clock::time_point now);
		// True when a missing file needs another pass.
		bool retry(std::chrono::steady_clock::time_point now);
		bytes get(u32 id) const;
		bytes rank_badge(u32 rank) const;
		std::uint64_t revision() const noexcept;
		// Tests can observe a completed read pass even while releasing the cache.
		std::function<void()> idle_wait() const;
	};

	void load(bool search = false) noexcept;
	std::string poll_search(const std::shared_ptr<search_badge::reader>& from, std::chrono::steady_clock::time_point now);
	void retry(std::chrono::steady_clock::time_point now);
	bytes get(u32 id);
	bytes get(picture id);
	bytes rank_badge(u32 rank);
	// Moves when a picture arrives, which can be after the notice it belongs to was first drawn.
	std::uint64_t revision() noexcept;
} // namespace pbd::notice_art
