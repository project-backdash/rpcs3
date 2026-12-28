#pragma once

#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

// The files through which a game deals with the launcher. A held game reports that it is ready, looks for the file that
// names what it shall play, and says why it ended when none came.
namespace pbd::launcher_files
{
	// Writes the whole text beside `file` and moves it into place, so the launcher never reads half of it. An existing
	// file is never replaced.
	bool publish(const std::filesystem::path& file, std::string_view text);

	// Whether a held game looks again after a read that failed with `error`: until the file is there when it is absent, up
	// to a second when the read was denied.
	class file_wait
	{
		pbd::numbered_files::denied_read m_denied;

	public:
		bool again(std::string_view error, std::chrono::steady_clock::time_point now);
	};

	// The report of a held game that ended before it was given a game.
	std::string ended_text(std::string_view schema, std::string_view reason, std::uint64_t waited_ms);

	// Its reason. A window that the player closed names no refusal.
	const char* end_reason(const char* reason, bool player_closed);
} // namespace pbd::launcher_files
