# Predicted fight start

Switch: `PBD_PEER_FIGHT_START` (the first actionable tick). Code: the `peer.fight_start`,
`peer.predict_fight_start`, `peer.live.suppress` and `peer.live.edge_carry` fields of the session state in
`rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`, used by
[`pbd_phase_input_steps.h`](../../rpcs3/Emu/PBD/emulator/rollback/pbd_phase_input_steps.h) through `assign_phase_delay()` in
`pbd_rollback_session_correction.cpp`. This builds on [phase delay](netcode-phase-delay.md).

## Why

Detecting the first fight boundary is retrospective. Shrinking the delay only after it would leave the first
actionable ticks of the round at the lockstep delay L. For example, at D 2 and L 4, ticks 226 to 231 would be fed from
samples four boundaries old, and 232 from three.

In the start state the launcher uses, a button that goes down at tick 226 or later starts an attack. One that goes down
at 225 and stays held does nothing: the game buffers nothing before the round, so a press needs its edge inside
actionable time.

## How

`PBD_PEER_FIGHT_START = X` names the start state's first actionable tick (226; the launcher reads it from the start
state's declaration).

- The samples of boundaries X-L .. X-D-1 only have ticks below X to go to, and those are already fixed. They are
  dropped ("predrop"), and tick X is fed by boundary X-D at delay D.
- A button that went down inside the dropped window would otherwise first appear at X as a fresh press, which the game
  would turn into an attack the offline game never starts. Such buttons stay masked until they are physically released
  (`peer.live.suppress`). Directions are never masked.

With the phase delay on and X named, the delay shrinks before X and ticks from X up to the detection use ordinary
rollback prediction; normal input/prediction bounds can still hold. Without either, the delay shrinks after the first
fight boundary is detected. Peer records print the policy as `fight_mode` 2 and 0.

A prediction that does not come true within 8 boundaries returns to lockstep until the detection.

## Live sets with no input delay

A live set has no start state and names no X. With D 0 the scheduler reads X from the game's round state instead
(`observe_round_call()`, `peer.round_start`): in the battle scene (17) the pending phase word is 4 while the
round-start counter counts one per update from 0, and the update that reads 169 is the round's first fight update,
with pending phase 5. At a lockstep boundary b of the round call, X = b + 169 - counter. The value stands while the
fight phase is pending and is cleared by any other phase, an unreadable word or a count past 169.

The samples of boundaries X-L .. X-1 are dropped as above and tick X runs the sample of boundary X. Boundary X is a
lockstep boundary with no lead, so each PC waits there once for the other's word of tick X. The prediction does not apply:
the lockstep classification is not changed.

X only places this PC's own samples. A wrong X costs pace (too early: the lead is gone for a boundary or more and
then returns) or delay (too late or absent: the lead leaves in the fight); it never changes a word that was sent.

## Edges of released buttons

The opposite case: a button that tick X-1 still carries (its sample is L boundaries old), that was released inside the
dropped window and is down again in the first sample fixed afterwards, would reach the game without a rising edge (down
at X-1, down at X), and the press would be swallowed.

- Such a bit is left out of that one tick (`peer.live.released`, "edge_deferred" rows).
- If the button is already up again at the next fixed sample (a one-frame tap), the bit is added to that sample
  (`peer.live.edge_carry`, "edge_carried" rows).

When the next fixed sample is available, this preserves the press with a one-tick deferral. The input extent and
forced-drop rules still apply.
