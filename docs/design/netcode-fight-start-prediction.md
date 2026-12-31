# Predicted fight start

Switch: `PBD_PEER_FIGHT_START` (the first actionable tick). Code:
[`pbd_phase_input.cpp`](../../rpcs3/Emu/PBD/emulator/rollback/pbd_phase_input.cpp). Its state is the `peer` part of
the session state in `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`. This builds on [phase delay](netcode-phase-delay.md).

## First actionable tick

The first fight boundary is known only after it has run. A delay that shrinks only then leaves the first actionable
ticks of the round at the lockstep delay L: at D 2 and L 4 they would be fed from samples four boundaries old.

The scheduler treats the first tick that accepts an attack as the start of the fight.

## Scheduling samples

`PBD_PEER_FIGHT_START` names this tick X. The launcher uses the checkpoint declaration's
`first_actionable_tick` unless the launch environment already supplies X.

- The samples of boundaries X-L .. X-D-1 only have ticks below X to go to, and those are already fixed. They are
  dropped ("predrop"), and tick X is fed by boundary X-D at delay D.
- To avoid turning an earlier press into a fresh one at X, the scheduler masks newly pressed buttons
  in the dropped samples until release (`peer.live.suppress`). Directions are never masked.

With the phase delay on and X named, the delay shrinks before X, and the ticks from X up to the detection use ordinary
rollback prediction; the usual limits on input and prediction still apply. Without either, the delay shrinks after the
first fight boundary is detected. Peer records print the two cases as `fight_mode` 2 and 0.

If no fight boundary comes within 8 ticks of X, the session goes back to lockstep until one does.

## Live sets with no input delay

Without a supplied X at D 0, `observe_round_call()` estimates `peer.phase.round_start`.
In scene 17 during the round call, boundary b gives X = b + 169 − counter for counts through 169.
A higher round-call count clears X. The pending fight phase keeps the last estimate regardless of the count.
Other scenes, other phases or unreadable state clear it.

The samples of boundaries X-L .. X-1 are dropped as above and tick X runs the sample of boundary X. Boundary X is a
lockstep boundary with no lead, so each PC waits there once for the other's word of tick X. No tick is predicted here:
the boundaries stay lockstep boundaries until the fight is detected.

X only places this PC's own samples. A wrong X costs pace (too early: the lead is gone for a boundary or more and
then returns) or delay (too late or absent: the lead leaves in the fight); it never changes a word that was sent.

## Edges of released buttons

The opposite case: a button that tick X-1 still carries (its sample is L boundaries old), that was released inside the
dropped window and is down again in the first sample fixed afterwards, would reach the game without a rising edge (down
at X-1, down at X), and the press would be swallowed.

- Such a bit is left out of that one tick (`peer.live.released`). The record of the session's end counts these in `edges_deferred`.
- If the button is already up again at the next fixed sample (a one-frame tap), the bit is added to that sample
  (`peer.live.edge_carry`).

When the next fixed sample is available, this preserves the press with a one-tick deferral. The input extent
still applies.
