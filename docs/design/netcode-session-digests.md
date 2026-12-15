# Loading-screen exits and session digests

## Loading-screen exit

Source: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

EXIT GATE (PBD_SESSION_EXIT_GATE=1, with function probes at the two screens' readiness tests): the pre-battle screens 8
and 12 end on the first frame their queued files are ready (data slots in state 7), which depends on host file I/O and inflate speed, so
each peer would run them for a different number of frames and objects that already tick there would drift. With the gate the function probe records the first index at which the screen's LAST
readiness test finds its slot ready, both peers exchange it in every datagram and the test is held failing (the slot's state word is masked
for that one call) until index max(ready_A, ready_B) + lag: both screens end on the same frame.

## Stage state

Source: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

STAGE DIGEST: at each match start both peers digest the random parameter of every mob controller
created outside the battle (each controller's flee radius; pbd::fn_hook::stage_controllers) and exchange it in every datagram; a
difference fails the session at once (session_stage_mismatch) instead of about 1000 fight frames later.

## Segment state

Source: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

SEGMENT STATE DIGEST: after the syncs of every segment (session start included) both peers digest the
menu state a match depends on (both picks, both cursors, the random-panel words, the stage id, the game-flow counter,
the character-availability word and the generator word) and exchange it (in every datagram, by segment);
a difference fails the session at that segment (session_segment_state_mismatch) instead of ~220 ticks later at match start.
The session start's digest also covers the game save image and both player records (pbd_setup_digest.h); a difference
there is session_setup_mismatch, and a digest that could not read them all is session_setup_unreadable.

## Options and button maps

Source: `rpcs3/Emu/PBD/emulator/peer/pbd_peer_match.h`.

OPTIONS DIGEST:
the options that shape a VS fight are digested at the session start (the option
SOURCES the lockstep menus replay inputs from, plus the save-data options, the character-select cursors and handicaps) and at every
match start (the applied values: rounds, time, guard damage, handicaps, CPU flags / human mask, applied vitality, button maps) and
exchanged in every datagram; a difference ends the session (session_options_mismatch). Sequence number 0x10000 = session start,
m = match m. BUTTON MAPS: different configurations are legitimate, so at the start barrier each peer sends the 32-byte map of the
side it plays (its slot in the button-map table) and installs the other peer's map in the other side's slot: both peers map both ports alike.
