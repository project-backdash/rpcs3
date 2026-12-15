#pragma once

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/display/pbd_presentation_rows.h"
#include "util/logs.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

LOG_CHANNEL(pbd_presentation_log, "PBD Presentation");

// Appends game-presentation.jsonl. Callers only queue rows under a short lock and a writer thread appends them, so no
// caller waits on the disk.
namespace pbd::presentation
{
	class journal
	{
	public:
		// One per process and never destroyed: a report may come from any thread until the process exits, and the writer
		// thread may still be appending then.
		static journal& get()
		{
			static journal* const instance = new journal(folder_from_environment());
			return *instance;
		}

		void hosted(bool value)
		{
			record([value](rows& state)
				{
					return state.hosted(value);
				});
		}

		void swapchain(bool flip_model, std::int32_t present_mode)
		{
			record([flip_model, present_mode](rows& state)
				{
					return state.swapchain(flip_model, present_mode);
				});
		}

		void keyboard(bool raw)
		{
			record([raw](rows& state)
				{
					return state.keyboard(raw);
				});
		}

	private:
		const std::filesystem::path m_file;
		std::mutex m_lock;
		rows m_rows;
		std::string m_queued;
		bool m_writing = false;
		// Touched only by the writer thread; one runs at a time.
		bool m_failed = false;

		explicit journal(const std::filesystem::path& folder)
			: m_file(folder.empty() ? folder : folder / file_name)
		{
		}

		static std::filesystem::path folder_from_environment()
		{
#if defined(_WIN32) || defined(__linux__)
			const auto* pages = pbd::configuration::current().find_native("PBD_TICK_PROBE_PAGES");
			const auto* output = pbd::configuration::current().find_native("PBD_TICK_PROBE_OUTPUT");
			return pages && output ? run_folder(pages, output) : std::filesystem::path();
#else
			return {};
#endif
		}

		template <typename Change>
		void record(Change change)
		{
			if (m_file.empty())
				return;
			{
				std::lock_guard lock(m_lock);
				const auto row = change(m_rows);
				if (!row)
					return;
				m_queued += *row;
				if (std::exchange(m_writing, true))
					return;
			}
			std::thread(&journal::drain, this).detach();
		}

		// Appends until the queue is empty, then lets the next report start a writer again.
		void drain()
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
				std::ofstream out(m_file, std::ios::binary | std::ios::app);
				out.write(text.data(), static_cast<std::streamsize>(text.size()));
				if (!out.flush() && !std::exchange(m_failed, true))
					pbd_presentation_log.warning("Could not append to game-presentation.jsonl in the run folder; the run "
												 "summary will not say how frames and keys travelled.");
			}
		}
	};
} // namespace pbd::presentation
