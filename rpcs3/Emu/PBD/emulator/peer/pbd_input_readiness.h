#pragma once

// Which boundaries wait for the other PC's inputs, and which received inputs a boundary may use.

#include "Emu/PBD/core/peer/pbd_peer_inputs.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_engine.h"
#include "Emu/PBD/emulator/peer/pbd_peer_match.h"

namespace pbd::session_runtime
{
	// One boundary's view of the inputs (boundary::readiness). It only reads, and its references expire with the boundary call.
	struct input_readiness
	{
		const tick_rows& rows;
		const session_state& session;
		const tick_carry& carried;
		const pbd::rollback::repeated_tick& reexecution;
		const correction_state& correction;
		const pbd::throw_break::session_state& throw_break;
		const bool& round_lifecycle;
		const u32 ledger_delay, peer_window_end; // a diagnostic run's windows, both 0 in a player build
		const peer_state& peer;

		input_readiness(const rollback_engine& engine, const peer_state& link_peer)
			: rows(engine.rows), session(engine.session), carried(engine.carried), reexecution(engine.reexecution),
			  correction(engine.correction), throw_break(engine.throw_break), round_lifecycle(engine.round_lifecycle),
			  ledger_delay(diagnostic_hooks::ledger_delay(engine)), peer_window_end(diagnostic_hooks::peer_window_end(engine)),
			  peer(link_peer)
		{
		}

		// Lockstep: a boundary runs only with the inputs received for it, outside the fights and before the rollback window.
		bool phase_lockstep(u32 i) const;
		bool lockstep(u32 i) const;
		bool all_known_at(u32 now) const;
		bool remote_left(u32 t) const;

		// Whether boundary `now` may use the word received for tick t, and the word it runs there: that one, or the last
		// usable one before it as the prediction.
		bool usable(u32 t, u32 now) const;
		u16 remote_word(u32 t, u32 now) const;

		// A neutral load injects zero regardless of the pad. Keep a received word for the
		// recording, but leave a missing one to keep_neutral_word at confirmation.
		u16 remote_row_word(u32 t, u32 now) const
		{
			if (session.enabled && rows.neutral_at(t))
				return usable(t, now) ? rows.peer_remote_value[t] : 0;
			return remote_word(t, now);
		}
		u32 first_unconfirmed(u32 now) const;

		// The words a throw break reads ahead of its own tick.
		bool lookahead_wrong(u32 t, u32 now) const;
		bool lookahead_arrived(u32 index) const;

		// The first row from scan_from that ran another word of the other player than boundary `now` may use, or a row at or
		// past `end` when there is none before it. A word the remote fighter read ahead counts as the row's own does, whether
		// or not that has arrived. The caller's settled(t) tells that a usable word cannot change row t.
		template <typename Settled>
		u32 first_mispredicted(u32 end, u32 now, Settled settled, u32 confirmed = ~0u) const
		{
			u32 t = peer.confirmation.scan_from;
			// When keeping neutral words for the recording, visit only the advancing prefix. A missing word
			// cannot change any execution in this run. Fresh-input pacing still compares every usable word.
			if (confirmed < end && peer.confirmation.only_neutral_before(end))
			{
				while (t < confirmed)
					settled(t++);
				return end;
			}
			return peer_inputs::first_mispredicted(t, end, [&](u32 tick) { return lookahead_wrong(tick, now); },
				[&](u32 tick)
				{
					return usable(tick, now) && !settled(tick) && rows.sample_at(tick).raw[1 - peer.role] != rows.peer_remote_value[tick];
				});
		}
	};

	// Whether row t ran neutral inputs. The game consumed neutral whatever word arrived for it, so there is no misprediction to
	// replay; the row keeps that word for the recording.
	inline bool keep_neutral_word(tick_rows& rows, const session_state& session, u32 role, u32 t)
	{
		if (!session.enabled || !rows.neutral_at(t))
			return false;
		rows.claim_sample(t).raw[1 - role] = rows.peer_remote_value[t];
		return true;
	}
} // namespace pbd::session_runtime
