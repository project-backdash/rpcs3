#pragma once

#include "util/types.hpp"

// Guest memory snapshots at a game's match initializer, where a replay writes its carried values. Diagnostic builds
// only; player builds compile both calls as no-ops.
namespace pbd::anchor_dump
{
	// PBD_ANCHOR_DUMP=<folder>: writes the anchor's guest memory to the next free anchor-<game>-<index>.bin, so a live
	// game and its replay can share a folder.
	void write(u32 game, const char* side) noexcept;

	// At the replay's match initializer, after its carry: with PBD_TEST_ANCHOR_PASTE copies the named ranges from a
	// snapshot first, then writes the anchor snapshot. False when anything could not be read or written.
	bool replay_anchor(u32 game) noexcept;

	// True when a replay must not start: a test switch is set without the replay's opt-in. The
	// log names the switch.
	bool replay_refuses_test_switches() noexcept;
} // namespace pbd::anchor_dump
