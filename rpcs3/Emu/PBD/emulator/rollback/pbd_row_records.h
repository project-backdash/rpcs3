#pragma once

// The records written beside a run's rows: the journal of predicted and corrected ticks, a peer match's totals and the
// host's timing under Wine.

#include "Emu/PBD/emulator/rollback/pbd_rollback_engine.h"
#include "Emu/PBD/emulator/peer/pbd_peer_match.h"

namespace pbd::session_runtime
{
	// Only a measured game writes these two. A corrected tick counts for the replay's pace in every game.
	void write_predicted_row(const pbd::configuration::environment& switches, correction_state& correction, u32 index, const update_sample& row);
	void write_corrected_row(const pbd::configuration::environment& switches, correction_state& correction, pbd::replay_pacing::channel& pacing,
		u32 index, const update_sample& row);

	// The totals of a peer match that ends with its input script.
	void write_peer_end(const tick_rows& rows, const pbd::replay_pacing::channel& pacing, peer_state& peer);

	// Under Wine only: the host_timing row of tick-correction.jsonl when one is due, or the last one at the session's end.
	void write_host_timing(pbd::host_timing::state& timing, correction_state& correction, write_capture& writes, u32 next_index,
		const peer_state::prediction_state& prediction, bool end) noexcept;
} // namespace pbd::session_runtime
