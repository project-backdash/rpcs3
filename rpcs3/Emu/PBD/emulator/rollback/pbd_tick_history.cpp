#include "Emu/PBD/emulator/rollback/pbd_tick_history.h"

namespace pbd::session_runtime
{
	void tick_rows::extend(bool match_observations, bool retain_all)
	{
		const u32 through = extent();
		samples.resize(through, retain_all);
		ticks.resize(through, retain_all);
		entry_assigned.resize(through, retain_all);
		live_inputs.resize(through, retain_all);
		entry_sample.resize(through, retain_all);
		entry_sampled.resize(through, retain_all);
		live_fixed.resize(through, retain_all);
		peer_remote_value.resize(through, retain_all);
		peer_remote_arrival.resize(through, retain_all);
		session_start_suppressed.resize(through, retain_all);
		session_start_masked_at.resize(through, retain_all);
		session_start_executed_at.resize(through, retain_all);
		match_ticks.resize(through, retain_all);
		input_neutral_ticks.resize(through, retain_all);
		lockstep_ticks.resize(through, retain_all);
		if (match_observations)
		{
			match_replay_observations.resize(through, retain_all);
			match_replay_observed.resize(through, retain_all);
		}
	}

	u32 tick_rows::extent() const noexcept
	{
		// The guest counter and wire identities are signed 32-bit values.
		return session_continuous ? 0x7fff0000u : static_cast<u32>(inputs.size());
	}
} // namespace pbd::session_runtime
