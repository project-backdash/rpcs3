#include "Emu/PBD/platform/display/pbd_presentation_journal.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "util/logs.hpp"

#include <cstddef>
#include <fstream>
#include <new>

namespace
{
	LOG_CHANNEL(pbd_presentation_log, "PBD Presentation");
} // namespace

namespace pbd::presentation
{
	journal& journal::get()
	{
		alignas(journal) static std::byte storage[sizeof(journal)];
		static journal* const instance = ::new (storage) journal;
		return *instance;
	}

	void journal::hosted(bool value)
	{
		record([value](rows& state)
			{
				return state.hosted(value);
			});
	}

	void journal::swapchain(bool flip_model, std::int32_t present_mode)
	{
		record([flip_model, present_mode](rows& state)
			{
				return state.swapchain(flip_model, present_mode);
			});
	}

	void journal::keyboard(bool raw)
	{
		record([raw](rows& state)
			{
				return state.keyboard(raw);
			});
	}

	std::filesystem::path journal::folder_from_environment()
	{
#if defined(_WIN32) || defined(__linux__)
		const auto* pages = pbd::configuration::current().find_native("PBD_TICK_PROBE_PAGES");
		const auto* output = pbd::configuration::current().find_native("PBD_TICK_PROBE_OUTPUT");
		return pages && output ? run_folder(pages, output) : std::filesystem::path();
#else
		return {};
#endif
	}

	void journal::drain()
	{
		for (std::string text;;)
		{
			{
				std::lock_guard lock(m_lock);
				if (m_queued.empty())
				{
					m_writing = false;
					return;
				}
				text = std::exchange(m_queued, {});
			}
			try_optional([&]
			{
				std::ofstream out(m_file, std::ios::binary | std::ios::app);
				out.write(text.data(), static_cast<std::streamsize>(text.size()));
				if (!out.flush() && !std::exchange(m_failed, true))
					pbd_presentation_log.warning("Could not append to game-presentation.jsonl in the run folder; the run "
											 "summary will not say how frames and keys travelled.");
			});
		}
	}
} // namespace pbd::presentation
