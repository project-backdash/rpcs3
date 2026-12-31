#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_file_host.h"
#include "Emu/PBD/core/util/pbd_small_file.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"

#include <algorithm>
#include <mutex>

namespace pbd::game_overlay
{
	namespace
	{
		constexpr std::size_t max_rank_badge_bytes = 2 * 1024 * 1024, max_rank_name_bytes = 24;

		std::string event_text(std::uint64_t generation, std::uint64_t serial, std::string_view action, std::uint32_t selected)
		{
			return "PBD-EVENT-1\ngeneration=" + std::to_string(generation) + "\nserial=" + std::to_string(serial) +
			       "\naction=" + std::string(action) + "\nselected=" + std::to_string(selected) + "\n";
		}

		struct shared_state
		{
			std::mutex mutex;
			snapshot current;
			std::uint64_t back_generation = 0;
			std::atomic<bool> pointer_captured{false};
		} shared;
	} // namespace

	parse_result read(const std::filesystem::path& path)
	{
		const auto text = pbd::small_file::read(path, max_file_bytes);
		return text.value ? parse(*text.value) : parse_result{{}, text.error};
	}

	std::shared_ptr<const std::vector<std::uint8_t>> read_rank_badge(const std::filesystem::path& directory, std::uint32_t rank)
	{
		constexpr std::string_view png = "\x89PNG\r\n\x1a\n";
		if (directory.empty() || !directory.is_absolute() || rank > pbd::game_profile::top_rank)
			return {};
		const auto path = directory / ("rank_" + std::string(rank < 10 ? "0" : "") + std::to_string(rank) + ".png");
		const auto file = pbd::small_file::read(path, max_rank_badge_bytes);
		if (!file.value || file.value->size() <= png.size() || !file.value->starts_with(png))
			return {};
		return std::make_shared<const std::vector<std::uint8_t>>(file.value->begin(), file.value->end());
	}

	std::filesystem::path rank_badge_directory()
	{
		return pbd::configuration::current().path("PBD_RANK_BADGES");
	}

	std::vector<std::string> parse_rank_names(std::string_view list)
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

	std::string_view rank_name(std::uint32_t rank)
	{
		static pbd::configuration::decoded_switch<std::vector<std::string>> decoded;
		const auto& names = decoded.get([](const auto& switches)
			{
				const char* value = switches.find("PBD_RANK_NAMES");
				return parse_rank_names(value ? value : "");
			});
		return rank < names.size() ? std::string_view(names[rank]) : std::string_view{};
	}

	std::atomic<bool>& pointer_captured() noexcept
	{
		return shared.pointer_captured;
	}

	void publish(const snapshot& value)
	{
		std::lock_guard lock(shared.mutex);
		if (!value.visible || value.generation != shared.current.generation)
			shared.back_generation = 0;
		shared.current = value;
	}

	void hide_selection()
	{
		std::lock_guard lock(shared.mutex);
		if (shared.current.selection_transition)
		{
			shared.current.selection_transition = false;
			shared.current.visible = false;
			shared.back_generation = 0;
		}
	}

	snapshot load()
	{
		std::lock_guard lock(shared.mutex);
		return shared.current;
	}

	bool request_back()
	{
		std::lock_guard lock(shared.mutex);
		if (!can_go_back(shared.current))
			return false;
		shared.back_generation = shared.current.generation;
		return true;
	}

	bool take_back(std::uint64_t generation)
	{
		std::lock_guard lock(shared.mutex);
		if (!generation || shared.back_generation != generation)
			return false;
		shared.back_generation = 0;
		return true;
	}

	bool requested() noexcept
	{
		const auto* value = pbd::configuration::current().find_native("PBD_MENU_CHANNEL");
		return value && *value;
	}

	bool event_writer::publish(const std::filesystem::path& directory, const snapshot& panel, std::string_view action)
	{
		// An older choice may still be waiting for the launcher. Give it its own serial until it is consumed.
		const auto prefix = "event-" + std::to_string(panel.generation) + "-";
		for (unsigned attempt = 0; attempt < 4; ++attempt)
		{
			const auto path = directory / (prefix + std::to_string(++serial) + ".pbd");
			const auto text = event_text(panel.generation, serial, action, panel.selected);
			switch (file_host::publish_serial(path, text))
			{
			case file_host::serial_publication::published: return true;
			case file_host::serial_publication::next_serial: continue;
			case file_host::serial_publication::failed: return false;
			}
		}
		return false;
	}
} // namespace pbd::game_overlay
