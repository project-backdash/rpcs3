#pragma once

// The state hashes the two PCs compare, and the count of ticks that went by without a comparison.

#include "Emu/PBD/emulator/peer/pbd_peer_match.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_history.h"
#include "Emu/PBD/emulator/session/pbd_session_state.h"

#include <array>
#include <filesystem>

namespace pbd::session_runtime
{
	// The hashes that count for tick t. Menu hashes default to none because character select retains install-specific state
	// until a match loads its records.
	inline u32 hash_mask(const tick_rows& rows, const session_state& session, s64 t) noexcept
	{
		return session.enabled && t >= 0 && rows.contains(static_cast<u32>(t)) && !rows.match_at(static_cast<usz>(t)) ? session.menu_hash_mask : 7u;
	}

	// One boundary's view of the comparison (peer_session::states). Its references expire with the boundary call.
	struct state_comparison
	{
		const tick_rows& rows;
		session_state& session;
		const std::filesystem::path& capture_directory; // where a mismatch leaves its files
		peer_state& peer;

		// Whether hashes of a tick confirmed here are still to be compared: ahead of the newest compared tick always, behind
		// it when they were overtaken on the way and the tick's row is still there.
		bool awaits(s32 tick) const;
		// Compares the other PC's hashes of a confirmed tick with this PC's. A difference is kept until decide or let_pass, so
		// the order in which the reports at hand are compared decides nothing.
		void record(u32 boundary, s32 tick, const std::array<u64, 3>& hashes, bool deferred);
		// Compares the reports that came before this PC had confirmed their ticks, up to tick `through`, which it has now.
		void take_waiting(u32 boundary, s32 through);
		// For a running scene, once everything at hand is compared. A difference that lasts ends the set, since the players
		// then see two fights; a shorter one never does. Returns false when the set ends.
		bool decide();
		// The scene of the differences is over: they are only logged.
		void let_pass();
		void log_passed(const pbd::confirmed_hash::comparison& compared);
		// A confirmed tick waits this long for the other PC's hashes, a minute, and is then counted as missing. The history can
		// give its row away again, so a set goes on when the other PC sends no hashes at all.
		static constexpr s32 longest_wait = 3600;
		void stop_waiting();
		// Counts the ticks from the newest compared one up to `end` as gone by without the other PC's report.
		void count_missing(u32 end);
		// Ends the running segment's counts before tick `end`, adds them to the session's and returns them.
		peer_state::confirmation_state::state_counts end_segment(u32 end);
	};
} // namespace pbd::session_runtime
