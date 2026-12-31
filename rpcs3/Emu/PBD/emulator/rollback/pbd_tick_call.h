#pragma once

// One tick at one boundary, as the steps that need no whole boundary take it.

#include "Emu/PBD/emulator/rollback/pbd_rollback_engine.h"
#include "Emu/PBD/emulator/peer/pbd_input_readiness.h"
#include "Emu/PBD/emulator/peer/pbd_peer_match.h"

namespace pbd::session_runtime
{
	// session-ended.json names a guard's end as its reasonCode, or as guard_failed with the guard in guardDetail.
	enum class guard_record : u8
	{
		code,
		detail
	};

	// Ends the run for `reason`; the first end stands. Host, writer and receiver threads may call it while the owner runs.
	// A guard's end goes through end_at_guard, whose name (a literal) is recorded only if its end is the first.
	void finish(rollback_engine& engine, peer_match& match, u32 reason, const char* guard = nullptr, guard_record record = guard_record::code) noexcept;
	inline void end_at_guard(rollback_engine& engine, peer_match& match, const char* name, guard_record record = guard_record::code) noexcept
	{
		finish(engine, match, guard_failed, name, record);
	}
	// For a failure whose callback must unwind first: boundary::end_failed_restore ends the run.
	void defer_guard_end(rollback_engine& engine, const char* name) noexcept;

	// What a boundary's steps share. Its references expire with the boundary call.
	struct session_step
	{
		rollback_engine& engine;
		peer_match& match;

		void finish(u32 reason) noexcept
		{
			session_runtime::finish(engine, match, reason);
		}
		void end_at_guard(const char* name, guard_record record = guard_record::code) noexcept
		{
			session_runtime::end_at_guard(engine, match, name, record);
		}
	};

	// The journal needs a snapshot of these counts, without access to the peer or the live row.
	struct correction_counters
	{
		u32 boundary, corrections, foreign, endpoint_changes;
	};

	// The tick's index and its row. Steps derive from it and add what else they use; its references expire with the
	// boundary call.
	struct tick_call : session_step
	{
		ppu_thread& ppu;
		const u32 index;
		update_sample& row;

		correction_counters counters() const noexcept
		{
			return {index, match.peer.prediction.corrections, match.peer.link.dropped_foreign, match.peer.link.endpoint_changes};
		}

		input_readiness readiness() const noexcept
		{
			return {engine, match.peer};
		}
		// fail() ends the run at a guard; soft_fail() records a round-transition guard in the row, and the run goes on.
		void fail(const char* message);
		void soft_fail(const char* message);
	};
} // namespace pbd::session_runtime
