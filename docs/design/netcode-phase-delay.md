# Phase delay in lockstep phases

Phase delay decides which tick each controller sample feeds. It is on in every peer session that a live controller plays.
Code: `assign_phase_delay()` in `rpcs3/Emu/PBD/emulator/rollback/pbd_phase_input.cpp`. Its state is the `peer` part of
the session state in `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

## Lockstep and prediction

The input boundary starts a numbered tick. D is the sender's chosen delay in ticks.
Each input datagram identifies the ticks its words belong to. Lockstep requires known inputs. Loading can use
fixed neutral words without a fresh packet. When the remote word is needed, a short lead can stall the game.

## Scheduling samples

- In a lockstep phase, the sample of boundary b goes to tick b + L, with L at least D. Once eight RTT samples
  exist, the transit allowance is `ceil((minimum RTT / 2 + 8 ms) / tick)`, using up to the last 32 samples,
  clamped to 1..6 in rounds or 1..30 at character select (scene 3/44). Before eight samples it uses D.
  The sender's throw-break lookahead is added to that allowance. L is the larger of D and the greatest such
  request in the current lockstep phase. It resets when a new lockstep phase begins or character-select
  classification changes; it does not decrease inside that phase.
- Ticks skipped when the delay grows repeat the newest fixed value (`fills` in the
  record of the session's end, which counts the cases below too).
- Back in the fight the target delay returns to D. An identical sample whose target is already fixed is redundant;
  a changed sample goes to the next free tick when available (`deferred`). Predicted-start predrops, an
  exhausted input extent or no free destination can discard a sample. The
  [fight-start rules](netcode-fight-start-prediction.md) describe the button-edge handling for predrops.
- Each change extends the fixed tail by one tick while the boundary advances by one, so the lead stays bounded even if
  every word changes. Each repeated word with a fixed target drains one tick of lead. A changed sample without a free
  tick counts as lost input (`forced`).

## No input delay

With D at zero, `choose_peer_input()` in `rpcs3/Emu/PBD/emulator/input/pbd_input_selection.cpp`
places the sample before the tick reads its word. Once any earlier lead drains, a fight tick can use
its own sample. Lockstep still targets L ticks ahead.

The lockstep classification used there is taken before the boundary's tick record, so the first fight boundary of a
round still counts as lockstep. The [predicted fight start](netcode-fight-start-prediction.md) removes the lead
before the round; without a prediction the lead leaves in the fight by the rules above.
