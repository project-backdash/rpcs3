#include "Emu/PBD/emulator/rollback/pbd_tick_history.h"

#include <new>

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
			keep_match_observations(through, retain_all);
	}

	void tick_rows::keep_match_observations(std::size_t through, bool retain_all) noexcept
	{
		try
		{
			// The flags last: their size says how far both arrays reach.
			match_replay_observations.resize(through, retain_all);
			match_replay_observed.resize(through, retain_all);
		}
		catch (const std::bad_alloc&)
		{
		}
	}

	u32 tick_rows::extent() const noexcept
	{
		// The guest counter and wire identities are signed 32-bit values.
		return session_continuous ? 0x7fff0000u : static_cast<u32>(inputs.size());
	}
} // namespace pbd::session_runtime
