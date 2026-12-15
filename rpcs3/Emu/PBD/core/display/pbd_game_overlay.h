#pragma once

#include "Emu/PBD/core/display/pbd_game_overlay_parser.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

namespace pbd::game_overlay
{
	inline parse_result read(const std::filesystem::path& path)
	{
		std::error_code ec;
		const auto size = std::filesystem::file_size(path, ec);
		if (ec)
			return {{}, "unavailable"};
		if (size > max_file_bytes)
			return {{}, "file_too_large"};
		std::ifstream file(path, std::ios::binary);
		if (!file)
			return {{}, "unavailable"};
		std::string text(static_cast<std::size_t>(size), '\0');
		if (size && !file.read(text.data(), static_cast<std::streamsize>(size)))
			return {{}, "read_failed"};
		return parse(text);
	}

	// Read <directory>/rank_NN.png on the update thread; rendering receives only the bytes. Missing or oversized files,
	// bad PNG signatures and non-absolute directories leave the panel with its rank text alone.
	inline constexpr std::uintmax_t max_rank_badge_bytes = 2 * 1024 * 1024;
	inline std::shared_ptr<const std::vector<std::uint8_t>> read_rank_badge(const std::filesystem::path& directory, std::uint32_t rank)
	{
		static constexpr std::array<char, 8> png{'\x89', 'P', 'N', 'G', '\r', '\n', '\x1a', '\n'};
		if (directory.empty() || !directory.is_absolute() || rank > max_rank_index)
			return {};
		const auto path = directory / ("rank_" + std::string(rank < 10 ? "0" : "") + std::to_string(rank) + ".png");
		std::error_code ec;
		const auto size = std::filesystem::file_size(path, ec);
		if (ec || size <= png.size() || size > max_rank_badge_bytes)
			return {};
		std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
		std::ifstream file(path, std::ios::binary);
		if (!file || !file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)) ||
			!std::equal(png.begin(), png.end(), bytes.begin(), [](char a, std::uint8_t b)
				{
					return static_cast<std::uint8_t>(a) == b;
				}))
			return {};
		return std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
	}

	// PBD_RANK_BADGES: the launcher's folder of rank badges (<profile>/rank-badges); empty when it names none.
	inline std::filesystem::path rank_badge_directory()
	{
#ifdef _WIN32
		const wchar_t* value = pbd::configuration::current().find_wide("PBD_RANK_BADGES");
		return value && *value ? std::filesystem::path(value) : std::filesystem::path{};
#else
		const char* value = pbd::configuration::current().find("PBD_RANK_BADGES");
		return value && *value ? std::filesystem::path(value) : std::filesystem::path{};
#endif
	}

	// PBD_RANK_NAMES: the launcher's rank names in index order, joined with '|'. A list with more names than the game has
	// ranks, or with a name that is empty, longer than 24 bytes or not printable ASCII, reads as no names.
	inline constexpr std::size_t max_rank_name_bytes = 24;
	inline std::vector<std::string> parse_rank_names(std::string_view list)
	{
		std::vector<std::string> names;
		if (list.empty())
			return names;
		for (;;)
		{
			const std::size_t end = std::min(list.find('|'), list.size());
			const std::string_view name = list.substr(0, end);
			if (name.empty() || name.size() > max_rank_name_bytes || names.size() == pbd::game_profile::rank_count ||
				!std::all_of(name.begin(), name.end(), [](char c)
					{
						return c >= ' ' && c <= '~';
					}))
				return {};
			names.emplace_back(name);
			if (end == list.size())
				return names;
			list.remove_prefix(end + 1);
		}
	}

	// The name the launcher gave a rank index, from PBD_RANK_NAMES read once; empty when it gave none.
	inline std::string_view rank_name(std::uint32_t rank)
	{
		static const std::vector<std::string> names = []
		{
			const char* value = pbd::configuration::current().find("PBD_RANK_NAMES");
			return parse_rank_names(value ? value : "");
		}();
		return rank < names.size() ? std::string_view(names[rank]) : std::string_view{};
	}

	inline std::string event_text(std::uint64_t generation, std::uint64_t serial, std::string_view action, std::uint32_t selected)
	{
		return "PBD-EVENT-1\ngeneration=" + std::to_string(generation) + "\nserial=" + std::to_string(serial) +
		       "\naction=" + std::string(action) + "\nselected=" + std::to_string(selected) + "\n";
	}

	// The session publishes the overlay from the owner thread; the renderer and the window's input on the Qt main thread
	// read it, and the window marks a pointer press the overlay owns.
	struct shared_state
	{
		std::mutex mutex;
		snapshot current;
		std::uint64_t back_generation = 0;
		std::atomic<bool> pointer_captured{false};
	};

	inline shared_state& state()
	{
		static shared_state value;
		return value;
	}
	inline std::atomic<bool>& pointer_captured() noexcept
	{
		return state().pointer_captured;
	}

	inline void publish(const snapshot& value)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (!value.visible || value.generation != shared.current.generation)
			shared.back_generation = 0;
		shared.current = value;
	}

	inline snapshot load()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return shared.current;
	}
	inline bool request_back()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (!shared.current.visible || shared.current.practice || shared.current.back.empty())
			return false;
		shared.back_generation = shared.current.generation;
		return true;
	}
	inline bool take_back(std::uint64_t generation)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		const bool answer = generation && shared.back_generation == generation;
		shared.back_generation = 0;
		return answer;
	}

	inline bool requested() noexcept
	{
#ifdef _WIN32
		const wchar_t* value = pbd::configuration::current().find_wide("PBD_MENU_CHANNEL");
		return value && *value;
#else
		return false;
#endif
	}
} // namespace pbd::game_overlay
