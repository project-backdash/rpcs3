#include "Emu/PBD/core/match/pbd_spectator_presentation.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <algorithm>
#include <mutex>

namespace pbd::spectator
{
	namespace
	{
		std::mutex surface_mutex;
		presentation surface;
		u64 surface_generation = 0;
	} // namespace

	std::optional<std::filesystem::path> requested_directory()
	{
		const auto* text = pbd::configuration::current().find_native("PBD_SPECTATOR_CHANNEL");
		if (!text || !*text)
			return {};
		return std::filesystem::path(text);
	}

	bool watch_capable()
	{
		return requested_directory().has_value() || !pbd::configuration::current().path("PBD_MATCH_STANDBY_CHANNEL").empty();
	}

	void presentation::add_input(u32 port, std::uint16_t held, std::uint16_t applied)
	{
		auto& runs = history[port];
		auto& count = history_count[port];
		if (count && runs[count - 1].held == held && runs[count - 1].applied == applied)
		{
			++runs[count - 1].frames;
			return;
		}
		if (count == history_runs)
		{
			std::copy(runs.begin() + 1, runs.end(), runs.begin());
			--count;
		}
		runs[count++] = {held, applied, 1};
	}

	void publish_presentation(u64 generation, const presentation& item)
	{
		std::lock_guard lock(surface_mutex);
		surface = item;
		surface_generation = generation;
	}

	presentation load_presentation(u64 generation)
	{
		std::lock_guard lock(surface_mutex);
		return generation && surface_generation == generation ? surface : presentation{.active = false};
	}

	bool active(u64 generation)
	{
		std::lock_guard lock(surface_mutex);
		return generation && surface_generation == generation && surface.active;
	}

	bool broadcast_active(u64 generation)
	{
		std::lock_guard lock(surface_mutex);
		return generation && surface_generation == generation && surface.active && surface.mode == view_mode::broadcast;
	}
} // namespace pbd::spectator
