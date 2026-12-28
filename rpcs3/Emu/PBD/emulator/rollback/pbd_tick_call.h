#pragma once

// One tick at one boundary, as the steps that need no whole boundary take it.

#include "Emu/PBD/emulator/rollback/pbd_rollback_engine.h"
#include "Emu/PBD/emulator/peer/pbd_input_readiness.h"
#include "Emu/PBD/emulator/peer/pbd_peer_match.h"

namespace pbd::session_runtime
{
	// Ends the run for `reason`; the first end stands. Host, writer and receiver threads may call it while the owner runs.
	void finish(rollback_engine& engine, peer_match& match, u32 reason) noexcept;

	// The tick's index and its row. Steps derive from it and add what else they use; its references expire with the
	// boundary call.
	struct tick_call
	{
		rollback_engine& engine;
		peer_match& match;
		ppu_thread& ppu;
		const u32 index;
		update_sample& row;

		void finish(u32 reason) noexcept
		{
			session_runtime::finish(engine, match, reason);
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
