#pragma once

#include "util/types.hpp"

#include <filesystem>
#include <string>
#include <string_view>

// A read-only recorder of one row per readable confirmed tick in online games: both fighters and the match facts.
//
// It is off unless the launcher names a folder in PBD_MOVE_TRACE when the game starts. Off, each session callback pays
// one test of a flag set at start. It adds no probe site, so on or off the game runs the same compiled code. On, each
// lobby session the game plays is recorded to <folder>/<session id>.rows: when a tick starts, the row of the tick before
// it is copied into a preallocated ring on the game thread, and only rows of confirmed ticks reach the file, which a
// separate thread writes. Outside a lobby session (a held game waiting, a watch, Practice, offline Versus, Arcade, a
// replay played back) nothing is recorded; only the replay reader records a whole session, the one it names in
// PBD_MOVE_TRACE_SESSION, with the same rows. The recorder reads guest memory and never writes it.
namespace pbd::move_observer
{
	// What a session's rows file holds: beside it, <file>.result.json says so to the reader.
	struct trace_result
	{
		u64 records = 0;
		u32 confirmed = 0; // Every complete row below this tick is in the file unless it failed.
		bool failed = false, closed = false;
	};
	// Puts the result into place whole, so a reader of the file before it never sees half of this one.
	bool write_result(const std::string& path, const trace_result& result);

	extern bool g_armed;

	inline bool armed() noexcept
	{
		return g_armed;
	}

	// Reads PBD_MOVE_TRACE once per process; returns whether it names an absolute folder, which arms the recorder.
	bool configure();
	// Arms the recorder to write into `folder`; an empty path disarms it.
	bool arm(const std::filesystem::path::value_type* folder) noexcept;
	// Whether a session's rows are being taken.
	bool recording() noexcept;
	// A lobby session starts (its set channel is bound), or the reader's session: each session's writer opens and closes
	// its own file off the game thread.
	void begin_session(std::string_view session_id) noexcept;
	// A session callback of `tick`.
	void begin_tick(u32 tick) noexcept;
	// The session restored the state at the start of `tick` to execute it again.
	void restored(u32 tick) noexcept;
	// Every tick below `through` is confirmed.
	void confirm(u32 through) noexcept;
	// Signals the writer to finish its confirmed rows and final result without waiting for the disk.
	void finish() noexcept;
} // namespace pbd::move_observer
