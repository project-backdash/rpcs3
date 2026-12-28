#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Utilities/File.h"

namespace pbd::launcher_files
{
	bool publish(const std::filesystem::path& file, std::string_view text)
	{
		// fs converts UTF-8 paths to extended-length Windows paths for both the write and the rename.
		fs::pending_file out(pbd::env::to_utf8(file));
		return out.file && out.file.write_checked(text.data(), text.size()) == text.size() && out.commit(false, true);
	}

	bool file_wait::again(std::string_view error, std::chrono::steady_clock::time_point now)
	{
		if (error == "read_failed")
			return !m_denied.lasts(now);
		m_denied.clear();
		return error == "unavailable";
	}

	std::string ended_text(std::string_view schema, std::string_view reason, std::uint64_t waited_ms)
	{
		return pbd::json::object_writer{}
		    .string("schema", schema)
		    .string("type", "ended")
		    .string("reason", reason)
		    .integer("waitedMs", waited_ms)
		    .line();
	}

	const char* end_reason(const char* reason, bool player_closed)
	{
		return player_closed ? "window_closed" : reason;
	}
} // namespace pbd::launcher_files
