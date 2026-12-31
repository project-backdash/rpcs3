#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Utilities/File.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/System.h"

#include <thread>

namespace pbd::launcher_files
{
	bool continue_setup()
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
		return !Emu.IsStopped() && !pbd::stop_request::requested();
	}

	bool publish(const std::filesystem::path& file, std::string_view text)
	{
		// fs converts UTF-8 paths to extended-length Windows paths for both the write and the rename.
		fs::pending_file out(pbd::env::to_utf8(file));
		return out.file && out.file.write_checked(text.data(), text.size()) == text.size() && out.commit(false, true);
	}

	void controller_wait(const std::filesystem::path& directory, std::uint64_t generation, std::uint32_t session,
		std::uint32_t role, bool wanted) noexcept
	{
		pbd::session_wait::controller_wanted().store(wanted, std::memory_order_release);
		if (directory.empty())
			return;
		try
		{
			const auto text = pbd::json::object_writer{}
			                      .string("schema", "pbd-session-controller-1")
			                      .string("nativeGeneration", std::to_string(generation))
			                      .integer("peerSession", session)
			                      .integer("role", role)
			                      .boolean("wanted", wanted)
			                      .line();
			fs::pending_file out(pbd::env::to_utf8(directory / "session-controller.json"));
			if (out.file && out.file.write_checked(text.data(), text.size()) == text.size() && out.commit(true, true))
				return;
		}
		catch (...)
		{
			// A missing notice cannot refuse a connected controller.
		}
		pbd_session_log.error("Session controller status could not be published.");
	}

	bool look_again(std::string_view error) noexcept
	{
		return error == "unavailable" || error == "read_failed";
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
