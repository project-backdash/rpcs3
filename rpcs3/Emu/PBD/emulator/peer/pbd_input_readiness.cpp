#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_input_readiness.h"
#include "Emu/PBD/emulator/input/pbd_input_ring.h"

bool pbd::session_runtime::input_readiness::phase_lockstep(u32 i) const
{
	if (session.enabled && rows.contains(i) && !rows.match_at(i))
		return true;
	const bool late = round_lifecycle && i > carried.last_fight_index + (peer.enabled ? peer.prediction.arrival_delay : ledger_delay);
	// Fight-start prediction: from the start state's first actionable tick until the first fight boundary is detected
	// (at most 8 ticks).
	if (late && peer.enabled && peer.phase.predict_fight_start && i >= peer.phase.fight_start && i < peer.phase.fight_start + 8 &&
		carried.last_fight_index < peer.phase.fight_start)
		return false;
	return late;
}

// Whether a peer session runs boundary i in lockstep: before the rollback window, or in a lockstep phase inside it.
bool pbd::session_runtime::input_readiness::lockstep(u32 i) const
{
	return i < peer.window_begin || diagnostic_hooks::past_peer_window(peer_window_end, peer.prediction.arrival_delay, i) || phase_lockstep(i);
}

// Lockstep entry resolves earlier mispredictions before executing the boundary.
// A correction retains its trigger's decision because last_fight_index moves during re-execution.
bool pbd::session_runtime::input_readiness::all_known_at(u32 now) const
{
	return reexecution.active() ? correction.window.all_known() : phase_lockstep(now);
}

// Session barrier: the other peer has already entered the NEXT segment; its inputs past that segment's first index (its exit from this
// segment) will never come and count as neutral here (it holds at the barrier; this peer is still loading).
bool pbd::session_runtime::input_readiness::remote_left(u32 t) const
{
	if (!session.enabled || session.segments.peer_newest <= session.segments.number)
		return false;
	const u32 next = session.segments.number + 1;
	return session.segments.peer.known(next) && t >= session.segments.peer.slot(next).index;
}

bool pbd::session_runtime::input_readiness::usable(u32 t, u32 now) const
{
	if (remote_left(t))
		return true;
	if (rows.peer_remote_arrival[t] < 0)
		return false;
	// What has arrived is the truth and can be executed at once.
	if (peer.prediction.use_arrived)
		return true;
	return t < peer.window_begin || rows.lockstep_ticks[t] || now >= t + peer.prediction.arrival_delay ||
	       diagnostic_hooks::past_peer_window(peer_window_end, peer.prediction.arrival_delay, now) || (t < now && all_known_at(now));
}

u16 pbd::session_runtime::input_readiness::remote_word(u32 t, u32 now) const
{
	if (usable(t, now))
		return rows.peer_remote_value[t];
	for (u32 k = t; k-- > 0;)
		if (usable(k, now))
			return rows.peer_remote_value[k];
	return 0;
}

u32 pbd::session_runtime::input_readiness::first_unusable(u32 now) const
{
	u32 u = peer.confirmation.scan_from;
	while (u < now && usable(u, now))
		u++;
	return u;
}

// With the throw break rule a row is confirmed only once the other PC's read-ahead words are usable; returns the first
// row from scan_from that is not.
u32 pbd::session_runtime::input_readiness::first_unconfirmed(u32 now) const
{
	const u32 unusable = first_unusable(now);
	if (!throw_break.on)
		return unusable;
	const u32 remote = 1 - peer.role;
	return pbd::throw_break::first_unconfirmed(peer.confirmation.scan_from, unusable, [&](u32 t) -> const pbd::throw_break::lookahead_use&
		{
			return rows.sample_at(t).throw_break[remote].use;
		},
		[&](u32 source)
		{
			return source < rows.extent() && rows.peer_remote_arrival[source] >= 0 && usable(source, now);
		});
}

// Whether a word the remote fighter read ahead at row t has arrived, is usable now and differs from the one the row ran.
bool pbd::session_runtime::input_readiness::lookahead_wrong(u32 t, u32 now) const
{
	if (!throw_break.on)
		return false;
	return pbd::throw_break::known_misprediction(rows.sample_at(t).throw_break[1 - peer.role].use, [&](u32 source) -> std::optional<u16>
		{
			if (source >= rows.extent() || rows.peer_remote_arrival[source] < 0 || !usable(source, now))
				return std::nullopt;
			return static_cast<u16>(mapped_mask(rows.peer_remote_value[source]));
		});
}

// A lockstep row is final once it runs, so wait for the words L ahead first; the other PC sends them before waiting, so
// neither depends on the other running first.
bool pbd::session_runtime::input_readiness::lookahead_arrived(u32 index) const
{
	if (!throw_break.on || !index || !rows.contains(index - 1))
		return true;
	const u32 remote = 1 - peer.role;
	return pbd::throw_break::lookahead_arrived(rows.sample_at(index - 1).throw_break[remote], index, throw_break.peer_lookahead[remote],
		[&](u32 source)
		{
			return source >= rows.extent() || rows.peer_remote_arrival[source] >= 0;
		});
}
