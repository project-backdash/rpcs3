#pragma once

#include "Emu/PBD/core/display/pbd_presentation_rows.h"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

// Appends game-presentation.jsonl. Callers only queue rows under a short lock and a writer thread appends them, so no
// caller waits on the disk.
namespace pbd::presentation
{
	class journal
	{
	public:
		// One per process and never destroyed: a report may come from any thread until the process exits, and the writer
		// thread may still be appending then.
		static journal& get();
		void hosted(bool value);
		void swapchain(bool flip_model, std::int32_t present_mode);
		void keyboard(bool raw);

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

		static std::filesystem::path folder_from_environment();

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
		void drain();
	};
} // namespace pbd::presentation
