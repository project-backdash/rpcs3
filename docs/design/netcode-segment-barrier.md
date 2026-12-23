# Scene alignment and menu synchronization

## Boundary input sampling

Source: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

In the `entry_value()` sampling path (`pbd_peer_match.cpp`), a shortened delay can skip recorded entry
samples. Their button bits (`0x0fff`, excluding directions `0xf000`) are ORed into the next sampled value.
The phase-delay push path instead assigns or drops samples under its own
[phase-delay](netcode-phase-delay.md) and [fight-start](netcode-fight-start-prediction.md) rules; merging is not
a guarantee that every physical tap survives every delay change.

## Menus and fights

Source: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

SESSION MODE (PBD_SESSION=1): the session starts from a LOCAL character-select savestate (each peer its own)
and runs menus and matches in ONE index space. A boundary whose scene selector is not a battle scene (17 or 16) is a MENU
boundary: phase lockstep (never predicted, never corrected), no scene check, the pause flag and input-counter restarts
tolerated; leaving the battle scene ends a match, not the session. The start state's counters and player hash are adopted as
observed (two installs differ there by construction); the fight contract (one battle tick per fight boundary, battle-side
consumer == initial + fight count) is unchanged.

## Random character panels

Source: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

RANDOM-PANEL SYNC:
when the character select starts it draws each side's random-panel character from the random generator, BEFORE a
first-run checkpoint is saved, so every checkpoint carries its own value and a confirm on the random slot would start
the fight with a different character on each peer.
At the session start and at every barrier INTO character select both peers set the two random-panel words from the
session seed (after the generator reseed; the select screen's roulette then steps them identically). Mechanism only: a value stock play
would have drawn; off outside sessions.

## Scene alignment

Source: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

Session ALIGNMENT BARRIER (peers): loading screens take a different number of frames on each host (scene 8 can take
16 frames on one and 20 on another), so outside a match every scene change starts a new SEGMENT: the peer that gets there
first holds before executing the segment's first boundary, both announce (segment number, first index, scene) in every
datagram, and both execute that boundary at the SAME index max(own, other's); the indices a peer skips are never
executed there (published at once; no correction can reach them). While the other peer is still in the previous segment its
inputs for indices past its announced exit count as neutral. Segment scenes must agree (else session_segment_mismatch).

## Menu synchronization

Source: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

Menu sync: at every barrier both peers set the game-flow frame counter to the larger
of the two announced values (monotone on both peers: the game compares it with cached frame numbers). A counter further ahead than
the segment start could be ends the session with session_segment_counter_invalid. At a barrier INTO a menu
scene both reseed the shared generator (S = seed(session, segment), flag 0 = srand) so random select and the stage roulette draw
the same values on both. The match-start reseed itself belongs to the function probes (PBD_MATCH_SEED).
