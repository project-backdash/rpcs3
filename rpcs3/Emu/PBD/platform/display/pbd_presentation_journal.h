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
	// A report becomes the last reported state only when a writer owns its row.
	template <class Change, class Start>
	void record_change(rows& reported, std::string& queued, bool& writing, Change change, Start start)
	{
		auto next = reported;
		if (const auto row = change(next))
		{
			queued += *row;
			start_writer(writing, queued, start);
			if (!writing)
				return;
		}
		// Remember hosted mode even before the first swap chain produces a row.
		reported = next;
	}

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

		journal() noexcept
			: m_file(journal_file(folder_from_environment))
		{
		}

		static std::filesystem::path folder_from_environment();

		template <typename Change>
		void record(Change change)
		{
			if (m_file.empty())
				return;
			try_optional([&]
			{
				std::lock_guard lock(m_lock);
				record_change(m_rows, m_queued, m_writing, change, [this]
				{
					std::thread(&journal::drain, this).detach();
				});
			});
		}

		// Appends until the queue is empty, then lets the next report start a writer again.
		void drain();
	};
} // namespace pbd::presentation
