# Scene alignment and menu synchronization

Code: `rpcs3/Emu/PBD/emulator/session/pbd_segment_barrier.cpp`.

## Menus and fights

A session runs its menus and its matches in one row of numbered boundaries. Each peer starts from a character-select state of
its own. The game's scene word decides what a boundary is:

- Scenes 16 and 17 are the battle. Its fights run with rollback; the parts between them run in lockstep.
- Every other scene is a menu boundary. It runs in lockstep: no input is predicted and nothing is corrected.
- Leaving the battle scenes ends a match, not the session.

## Scene alignment

A loading screen takes a different number of frames on each PC: 16 frames on one and 20 on the other, for example. So every
scene change except the one between the two battle scenes starts a new segment, and both peers begin it at the same boundary number:

1. The peer that arrives first waits before it runs the segment's first boundary.
2. Both announce the segment's number, first boundary and scene in every datagram.
3. Both run that first boundary at the larger of the two numbers. The peer with the smaller number skips the numbers between. They
   never run there, and no correction can reach them.

While one peer is still in the previous segment, the other's inputs past its announced exit count as neutral.

The peer that arrives last goes on at once, and a loading scene can last one tick. The waiting peer may then first hear of the segment
after this one. Every datagram therefore also carries the first boundary of the segment before, and the waiting peer aligns with that.

A loading scene runs neutral inputs and does not wait for the other peer's words, so a drop in the connection can leave a gap in
them that is longer than the 16 ticks of a datagram. The segment starts only once the gap is closed. The other peer resends the
16 ticks after the last one this peer has confirmed, and the waiting peer goes on confirming what arrives, so every report brings
the next 16. The other peer may meanwhile stand at the next barrier.

The session ends when the two announcements cannot belong together:

| What differs | Fault |
|---|---|
| The scenes of the segment | `session_segment_mismatch` |
| The other boundary number is more than 32,768 ahead, or not past the start of the segment before | `session_segment_index_invalid` |
| The other frame counter is more than 32,768 ahead | `session_segment_counter_invalid` |
| The other peer is already in a later segment and never told where this one starts | `session_segment_lost` |
| A predicted input before the change turned out wrong | `session_barrier_after_misprediction` |
| The other peer does not arrive within 120 seconds | `session_barrier_timeout` |

The player can leave during the wait.

## Menu synchronization

At every barrier both games get the same values:

- The game's frame counter is set to the larger of the two announced values. It never goes back: the game compares it with
  frame numbers it has stored.
- On the way into a menu scene the C library's random generator gets a seed made from the session seed and the segment number
  (`menu_seed()` in `rpcs3/Emu/PBD/core/session/pbd_stage_sync.h`). Random select and the stage roulette then draw the same on both.
- Names, ranks and the agreed records are written ([lobby presentation](lobby-presentation.md)).

The session start sets the frame counter and the generator from the session seed in the same way. The seed of a match itself is
set by the function probes (`PBD_MATCH_SEED`).

## Random character panels

When character select starts, the game draws the character of each side's random panel. A checkpoint is saved after that draw,
so each peer's checkpoint holds its own value, and a confirm on the random panel would start a different fight on each peer.
At the session start and at every barrier into character select both peers therefore set the two words from the session seed.
The roulette then steps them alike. Each value is a character number that the game itself could have drawn.

## Buttons and a shorter delay

When the delay gets shorter, `entry_value()` in `pbd_peer_session.cpp` can pass over recorded samples. Their button bits, not their
directions, are added to the next sample it takes. The [phase delay](netcode-phase-delay.md) places samples by its own rules and by those
of the [predicted fight start](netcode-fight-start-prediction.md). Neither rule promises that every tap survives every delay change.
