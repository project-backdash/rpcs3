#pragma once

#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string_view>
#include "Emu/PBD/core/util/pbd_exception_text.h"

namespace pbd::session_runtime
{
	// practice-inputs.jsonl: the words and moves of Practice's frames, for diagnosis only. Practice runs the same when it cannot
	// be opened or written.
	struct practice_input_capture
	{
		// Each port's last word written; a word is written again only when it changes.
		std::array<std::optional<u16>, 2> last{};

		bool open(const std::filesystem::path& path) noexcept;
		// Rows are worth building only while this holds.
		bool active() const noexcept
		{
			return opened && !stopped.load(std::memory_order_relaxed);
		}
		void append(std::string_view text) noexcept;
		void write_row(auto make) noexcept
		{
			if (active() && !pbd::try_optional([&] { append(make()); }))
				stopped = true;
		}
		void flush() noexcept;

	private:
		void flush_locked() noexcept;

		// The session's end may flush from another thread.
		std::mutex mutex;
		pbd::diagnostic_output file;
		bool opened = false;
		std::string buffer;
		std::atomic<bool> stopped{false};
		std::chrono::steady_clock::time_point flushed{};
	};
} // namespace pbd::session_runtime
