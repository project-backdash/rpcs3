#pragma once

// One run's ticks: the inputs of each and what the game made of them.

#include "Emu/PBD/core/practice/pbd_practice_rolling.h"
#include "Emu/PBD/core/replay/pbd_match_recording.h"
#include "Emu/PBD/core/rollback/pbd_update_script.h"
#include "Emu/PBD/core/session/pbd_session_history.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"

#include <atomic>
#include <vector>

namespace pbd::session_runtime
{
	struct update_totals
	{
		u64 completed = 0, injected = 0;
	};
	struct practice_anchor_metadata
	{
		bool valid = false;
		tick_sample tick{};
		u8 match = 0, neutral = 0, start = 0;
		update_totals prefix{};
	};
	// The owner thread writes a row and moves `published` past it once it can no longer change; other threads read only the
	// rows below `published`. Practice maps a frame to its rolling window, the other modes keep the absolute frame number.
	struct tick_rows
	{
		std::vector<pbd::update_inputs> inputs;
		// Moves only over confirmed rows, so the rows of a correction stay unpublished until they ran with the confirmed inputs.
		std::atomic<u32> published{0};
		// Owner total across rewinds. The status writer reads it only after the last callback.
		u64 published_steps = 0;
		// Health may outlive the history slot even when the writer has stopped accepting trace rows.
		std::atomic<bool> published_battle{false};

		void publish(u32 through) noexcept
		{
			const auto previous = published.load(std::memory_order_relaxed);
			if (through > previous)
				published_steps += through - previous;
			published_battle.store(through && contains(through - 1) && match_at(through - 1), std::memory_order_release);
			published.store(through, std::memory_order_release);
		}

		pbd::session_history::buffer<update_sample, rollback_session::max_updates> samples{0};
		bool practice_continuous = false;
		bool quiet_spectator = false;
		// A shared standby can instead bind to a replay, whose retained rows support writer rewind.
		bool quiet_watch() const noexcept
		{
			return quiet_spectator && session_history_rolling;
		}
		bool session_continuous = false, session_history_rolling = false;
		pbd::practice::rolling::window<2048> practice_window;
		update_totals owner_totals{}, practice_rewind_prefix{};
		practice_anchor_metadata practice_anchor{};
		pbd::session_history::buffer<tick_sample, rollback_session::max_updates> ticks{0};
		pbd::session_history::buffer<u8, rollback_session::max_updates> entry_assigned{};
		pbd::session_history::buffer<u16, rollback_session::max_updates>
			live_inputs{}; // Live controller: the owned port input fixed at each tick's first dispatch.
		pbd::session_history::buffer<u16, rollback_session::max_updates> entry_sample{};
		pbd::session_history::buffer<u8, rollback_session::max_updates> entry_sampled{};
		pbd::session_history::buffer<u8, rollback_session::max_updates> live_fixed{};
		pbd::session_history::buffer<u16, rollback_session::max_updates> peer_remote_value{};
		pbd::session_history::buffer<s32, rollback_session::max_updates> peer_remote_arrival{}; // Local boundary index at first receipt; -1 = not received.
		pbd::session_history::buffer<u8, rollback_session::max_updates> session_start_suppressed{};
		pbd::session_history::buffer<u8, rollback_session::max_updates> session_start_masked_at{}, session_start_executed_at{};
		pbd::session_history::buffer<u8, rollback_session::max_updates>
			match_ticks{}; // 1 = battle-scene boundary (session mode), set at the first dispatch of the tick
		// Session neutral input: loading scenes take a variable number of frames per host, so the game gets 0 on both
		// ports there while the row keeps the published value.
		pbd::session_history::buffer<u8, rollback_session::max_updates> input_neutral_ticks{};
		pbd::session_history::buffer<pbd::match_recording::observation, rollback_session::max_updates> match_replay_observations{0};
		pbd::session_history::buffer<u8, rollback_session::max_updates> match_replay_observed{0};
		pbd::session_history::buffer<u8, rollback_session::max_updates>
			lockstep_ticks{}; // 1 = tick dispatched in phase lockstep (received remote value is usable at once).

		u32 slot(u32 index) const noexcept
		{
			return practice_continuous ? practice_window.slot(index) : index;
		}

		// Every per-tick record grows together, to the session's extent; the replay observations only when a match is
		// recorded.
		void extend(bool match_observations, bool retain_all = false);
		// The replay observations of every tick below `through`. They only feed a recording's markers, so short of memory
		// they stay shorter than the other records and the recording is refused, never the match.
		void keep_match_observations(std::size_t through, bool retain_all = false) noexcept;
		u32 extent() const noexcept;

		// A watch lasts as long as the set it follows, so a watcher's session has no last update and its history rolls, as a
		// held game's does. A watcher never returns to an earlier row: each is final once published (history_retired).
		void roll_watch_history(bool match_observations)
		{
			session_continuous = session_history_rolling = true;
			extend(match_observations);
		}

		// Asked at every hook of a tick, so its body stays in the header.
		bool contains(u32 index) const noexcept
		{
			if (practice_continuous)
				return practice_window.owns(index);
			return index < extent() && (!session_history_rolling || pbd::session_history::buffer<u8, rollback_session::max_updates>::retained(
																		index, published.load(std::memory_order_acquire)));
		}

		pbd::update_inputs input_at(u32 index) const noexcept
		{
			return index < inputs.size() ? inputs[index] : pbd::update_inputs{};
		}

		// The *_at accessors read a tick's records and never change them; the claim_* accessors are the write path, and a
		// slot that still holds an older tick starts again from the default there (session_history::buffer::claim).
		const update_sample& sample_at(u32 index) const noexcept
		{
			return samples[slot(index)];
		}
		update_sample& claim_sample(u32 index) noexcept
		{
			return samples.claim(slot(index));
		}
		const tick_sample& tick_at(u32 index) const noexcept
		{
			return ticks[slot(index)];
		}
		tick_sample& claim_tick(u32 index) noexcept
		{
			return ticks.claim(slot(index));
		}
		const u8& match_at(u32 index) const noexcept
		{
			return match_ticks[slot(index)];
		}
		u8& claim_match(u32 index) noexcept
		{
			return match_ticks.claim(slot(index));
		}
		const u8& neutral_at(u32 index) const noexcept
		{
			return input_neutral_ticks[slot(index)];
		}
		u8& claim_neutral(u32 index) noexcept
		{
			return input_neutral_ticks.claim(slot(index));
		}
		const u8& start_executed_at(u32 index) const noexcept
		{
			return session_start_executed_at[slot(index)];
		}
		u8& claim_start_executed(u32 index) noexcept
		{
			return session_start_executed_at.claim(slot(index));
		}
	};
} // namespace pbd::session_runtime
