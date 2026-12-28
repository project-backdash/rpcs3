# Phase delay in lockstep phases

Phase delay decides which tick each controller sample feeds. It is on in every peer session that a live controller plays.
Code: `assign_phase_delay()` in `rpcs3/Emu/PBD/emulator/rollback/pbd_phase_input.cpp`. Its state is the `peer` part of
the session state in `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

## Why

Every datagram names the tick of each input value, so how far ahead a peer schedules its own samples is the sender's
business. The game's round intro, round transitions and ending are lockstep phases: every tick waits for the other
peer's input of that tick. With an input delay D below the one-way time, a lockstep phase runs at one tick per
(one-way time / D). On a 100 ms path at D 2 that is a hold of 13-24 ms on nearly every boundary until "Fight!": about
45 fps, with stuttering audio at the start and end of a round.

## How

- In a lockstep phase, the sample of boundary b goes to tick b + L, with L at least D. Once eight RTT samples
  exist, the transit allowance is `ceil((minimum RTT / 2 + 8 ms) / tick)`, using up to the last 32 samples,
  clamped to 1..6 in rounds or 1..30 at character select (scene 3/44). Before eight samples it uses D.
  The sender's throw-break lookahead is added to that allowance. L is the larger of D and the greatest such
  request in the current lockstep phase. It resets when a new lockstep phase begins or character-select
  classification changes; it does not decrease inside that phase.
- Ticks skipped when the delay grows repeat the newest fixed value (`fills` in the
  record of the session's end, which counts the cases below too).
- Back in the fight the target delay returns to D. An identical sample whose target is already fixed is redundant;
  a changed sample goes to the next free tick when available (`deferred`). Predicted-start predrops, the forced
  limit below, an exhausted input extent or no free destination can discard a sample. The
  [fight-start rules](netcode-fight-start-prediction.md) describe the button-edge handling for predrops.
- After 60 changed samples that found their tick taken, each further one is dropped (`forced`) until a sample finds its
  own tick free again. Forced samples count as lost input.

## No input delay

With D 0 a sample may feed the tick of its own boundary, so the sample is placed when the boundary chooses its
inputs (`choose_peer_input()` in `rpcs3/Emu/PBD/emulator/input/pbd_input_selection.cpp`), before the tick reads its
word. In a fight the lead is 0 and every tick runs its own boundary's sample. In a lockstep phase the lead is L as
above; without it both PCs would wait one transit on every boundary between rounds.

The lockstep classification used there is taken before the boundary's tick record, so the first fight boundary of a
round still counts as lockstep. The [predicted fight start](netcode-fight-start-prediction.md) removes the lead
before the round; without a prediction the lead leaves in the fight by the rules above.
