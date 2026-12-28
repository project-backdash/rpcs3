#include "Emu/PBD/core/match/pbd_notice_art.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_small_file.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"

#include <algorithm>
#include <mutex>
#include <system_error>

namespace pbd::notice_art
{
	namespace
	{
		constexpr std::size_t max_picture_bytes = 4 * 1024 * 1024, max_version_bytes = 256;
		constexpr std::chrono::seconds retry_every{10};

		struct shared_state
		{
			std::mutex mutex;
			folder pictures;
			// Every rank's plate from the launcher's rank badges (PBD_RANK_BADGES), for the plates beside the players' names.
			std::array<bytes, pbd::game_profile::top_rank + 1> rank_badges{};
			bool loaded = false, complete = false;
			std::chrono::steady_clock::time_point next_retry{};
		} shared;

		// The folder's recipe: version.txt holds recipe_version, with or without a line end.
		bool version_matches(const std::filesystem::path& directory)
		{
			std::error_code ec;
			const auto path = directory / "version.txt";
			if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec)))
				return false;
			auto text = pbd::small_file::read(path, max_version_bytes).value;
			while (text && !text->empty() && (text->back() == '\n' || text->back() == '\r'))
				text->pop_back();
			return text == recipe_version;
		}

		// A PNG's 8-bit colour type and size from its header: signature, then IHDR's width, height, bit depth and colour type.
		bool header_matches(const std::vector<std::uint8_t>& data, const entry& expected) noexcept
		{
			static constexpr std::array<std::uint8_t, 16> start{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
			if (data.size() < 33 || !std::equal(start.begin(), start.end(), data.begin()))
				return false;
			const auto word = [&](std::size_t at)
			{
				return pbd::bytes::be32(data.data() + at);
			};
			const std::uint8_t depth = data[24], colour = data[25];
			const bool type = colour == 6 || (expected.rgb && colour == 2);
			return word(16) == expected.width && word(20) == expected.height && depth == 8 && type;
		}

		bool all_in() noexcept
		{
			return shared.pictures.found == picture_count &&
			       std::all_of(shared.rank_badges.begin(), shared.rank_badges.end(), [](const bytes& badge)
					   {
						   return static_cast<bool>(badge);
					   });
		}
	} // namespace

	const std::array<entry, picture_count>& entries()
	{
		static const auto list = []
		{
			std::array<entry, picture_count> out{};
			out[static_cast<u32>(picture::placement_stone)] = {"placement-stone.png", 492, 192, false};
			out[static_cast<u32>(picture::placement_match)] = {"placement-match.png", 1000, 400, false};
			out[static_cast<u32>(picture::new_challenger)] = {"new-challenger.png", 1240, 168, false};
			out[static_cast<u32>(picture::select_flames)] = {"select-flames.png", 1280, 720, true};
			for (const u32 total : {5u, 4u})
				for (u32 lit = 0; lit <= total; ++lit)
					for (const bool flash : {false, true})
						if (const auto id = lamps(total, lit, flash))
							out[*id] = {"lamps-" + std::to_string(total) + "-" + std::to_string(lit) + (flash ? "-flash" : "") + ".png", 696, 320, false};
			return out;
		}();
		return list;
	}

	bytes read_picture(const std::filesystem::path& directory, u32 id)
	{
		if (id >= picture_count || directory.empty() || !directory.is_absolute())
			return {};
		const auto& expected = entries()[id];
		std::error_code ec;
		const auto path = directory / expected.name;
		if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec)) || ec)
			return {};
		const auto folder = std::filesystem::canonical(directory, ec);
		const auto file_path = ec ? std::filesystem::path{} : std::filesystem::canonical(path, ec);
		if (ec || file_path.parent_path() != folder)
			return {};
		const auto file = pbd::small_file::read(file_path, max_picture_bytes);
		if (!file.value)
			return {};
		auto data = std::make_shared<const std::vector<std::uint8_t>>(file.value->begin(), file.value->end());
		return header_matches(*data, expected) ? data : nullptr;
	}

	folder read_folder(const std::filesystem::path& directory)
	{
		folder out;
		if (directory.empty() || !directory.is_absolute() || !version_matches(directory))
			return out;
		out.recipe = true;
		for (u32 id = 0; id < picture_count; ++id)
			if ((out.pictures[id] = read_picture(directory, id)))
				out.found++;
		return out;
	}

	bool take_missing(folder& held, const folder& read) noexcept
	{
		bool taken = false;
		for (u32 id = 0; id < picture_count; ++id)
			if (!held.pictures[id] && read.pictures[id])
			{
				held.pictures[id] = read.pictures[id];
				held.found++;
				taken = true;
			}
		held.recipe = held.recipe || read.recipe;
		return taken;
	}

	std::optional<folder> load()
	{
		{
			std::lock_guard lock(shared.mutex);
			if (shared.loaded)
				return std::nullopt;
			shared.loaded = true;
		}
		auto read = read_folder(directory());
		std::array<bytes, pbd::game_profile::top_rank + 1> badges{};
		const auto badge_folder = pbd::game_overlay::rank_badge_directory();
		for (u32 rank = 0; rank < badges.size(); ++rank)
			badges[rank] = pbd::game_overlay::read_rank_badge(badge_folder, rank);
		std::lock_guard lock(shared.mutex);
		shared.pictures = read;
		shared.rank_badges = badges;
		shared.complete = all_in();
		return read;
	}

	std::optional<folder> retry(std::chrono::steady_clock::time_point now)
	{
		bool pictures_missing = false;
		std::array<bool, pbd::game_profile::top_rank + 1> badge_missing{};
		{
			std::lock_guard lock(shared.mutex);
			if (!shared.loaded || shared.complete || now < shared.next_retry)
				return std::nullopt;
			shared.next_retry = now + retry_every;
			pictures_missing = shared.pictures.found < picture_count;
			for (u32 rank = 0; rank < badge_missing.size(); ++rank)
				badge_missing[rank] = !shared.rank_badges[rank];
		}
		const auto read = pictures_missing ? read_folder(directory()) : folder{};
		std::array<bytes, pbd::game_profile::top_rank + 1> badges{};
		const auto badge_folder = pbd::game_overlay::rank_badge_directory();
		for (u32 rank = 0; rank < badges.size(); ++rank)
			if (badge_missing[rank])
				badges[rank] = pbd::game_overlay::read_rank_badge(badge_folder, rank);
		std::lock_guard lock(shared.mutex);
		bool found = take_missing(shared.pictures, read);
		for (u32 rank = 0; rank < badges.size(); ++rank)
			if (!shared.rank_badges[rank] && badges[rank])
			{
				shared.rank_badges[rank] = badges[rank];
				found = true;
			}
		shared.complete = all_in();
		return found ? std::optional<folder>(shared.pictures) : std::nullopt;
	}

	bytes get(u32 id)
	{
		std::lock_guard lock(shared.mutex);
		return id < picture_count ? shared.pictures.pictures[id] : bytes{};
	}

	bytes get(picture id)
	{
		return get(static_cast<u32>(id));
	}

	bytes rank_badge(u32 rank)
	{
		std::lock_guard lock(shared.mutex);
		return rank < shared.rank_badges.size() ? shared.rank_badges[rank] : bytes{};
	}
} // namespace pbd::notice_art
