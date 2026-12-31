# Loading-screen exits and session digests

Input datagrams carry digests of selected fields. When both reports for the same number are available,
a mismatch can end the session. The start can proceed on matching options without a start-state comparison.

## Loading-screen exit

Code: `rpcs3/Emu/PBD/emulator/session/pbd_exit_gate.cpp` and the probe in `rpcs3/Emu/PBD/emulator/game/pbd_function_hook_gates.cpp`.
It is on for every set and for a game held ready for one. `PBD_SESSION_EXIT_GATE=0` turns it off.

The files for VS (scene 8) and battle (scene 12) can become ready on different ticks.
The gate aligns the exits from these screens.

1. A function probe records the first boundary at which the screen's last readiness test finds its file ready.
2. Both peers exchange that boundary.
3. Until 8 boundaries after the later of the two, the test is made to fail: the file's state word is changed for that one call and put
   back after it.

The loader of a rematch is held in the same way. Each peer's boundary is fixed when it is first sent, and an open gate stays open for its
screen. A PC that has heard the other on this link waits up to 120 seconds for it to be ready, including in a friend room. This includes time
spent waiting for individual test results. Without that contact the limit is 60 seconds. Expiry ends the session with
`session_exit_gate_timeout`. A [lost path](native-network-recovery.md#recovery-start-and-end) still ends the set with
`peer_recovery_timeout` if recovery lasts 90 seconds.

An initial load with fixed picks and a rematch also have a boundary limit from the previous game's end or the start of the set.
They have 4,096 boundaries, plus 99 seconds at 60 frames per second and 2,048 boundaries for a repick. Neutral ticks
on each gated screen count separately, up to 7,200 per screen at 60 frames per second. A straight load can also
wait at the initialization gate. Time on one screen never extends another screen's clock.

When one player changes character, both PCs keep sampling the selection through the loads around the VS screen.
The selector still has the character countdown and 3,600 other samples. It counts up to 7,200 neutral ticks on
each of the two gated screens separately. Revisiting a screen gives it no new allowance.

## A round's result screen

Code: `rpcs3/Emu/PBD/core/session/pbd_exit_gate_rule.h` and the `style_gate` probe in
`rpcs3/Emu/PBD/emulator/game/pbd_function_hook_gates.cpp`.

At the result screen (battle phase 12), the style gate holds the readiness test for Mokujin's next style
until eight boundaries after both PCs report it ready.

1. Each PC notes the first boundary of the screen at which the resources the exit test asks for are loaded. A value from
   an earlier round is ignored. A rollback can move the first sight of a screen by a few boundaries, so sights within 60
   boundaries belong to one screen.
2. While the screen is held, the test's readiness method answers "not loaded". Loading goes on.
3. A tick that a rollback runs again gets the answer both PCs agreed on for its index. Spectator streams and replay files carry the
   answer with each frame.

A PC holds the screen only when the other one names the battle segment as its gated segment. Against a PC that does not,
nothing is held. A recording made without the hold has none on these frames and plays as it did. Once this PC is ready,
the wait for the other one has the limits above.

## Compared state

| Digest | When | Covers | Fault |
|---|---|---|---|
| Start state | session start | the segment digest below, the game's save image, both player records and the CPU the code is compiled for | `session_start_state_mismatch` |
| Segment | each segment, after its synchronization | picks, cursors, random panels, stage, frame counter, unlocks, seed | `session_segment_state_mismatch` |
| Stage | each match start | how many mob controllers were made outside the battle, and each one's random flee radius | `session_stage_mismatch` |
| Options | session start and each match start | the values that shape a fight, see below | `session_options_mismatch` |

- `session_digests` in `rpcs3/Emu/PBD/core/peer/pbd_peer_announcements.h` keeps both PCs' digests and is the one place that compares them.
  Either PC may be the first to reach a segment or a match.
- Peer packets carry a protocol version. They omit the [build family](../pbd-build-family.md).
- A segment or options digest that could not read all of its memory is not taken, so an unread value is never compared. At the
  session start the held game reads it again; later the next segment or match does.
- The start state is one combined digest. A difference cannot distinguish a code target mismatch from different game or save data.
- A setup digest that could not read all of its memory ends the session with `session_setup_unreadable`.
- The setup digest leaves out what may differ between two PCs: the save's creation stamp, the sound settings and the balance word
  (`rpcs3/Emu/PBD/core/session/pbd_setup_digest.h`).
- The segment digest is `take_segment_digest()` in `rpcs3/Emu/PBD/emulator/session/pbd_segment_barrier.cpp`; the stage digest is
  `record_stage_digest()` in `rpcs3/Emu/PBD/emulator/rollback/pbd_match_observation.cpp`.

## Options and button maps

`record_start_digest()` in `rpcs3/Emu/PBD/emulator/session/pbd_session_start_sync.cpp` covers what the menus will use: game mode, round
options, rules, wins, pause flag, the save's options and last characters, both cursors and both handicaps. A match start covers the values
that then apply: game mode, round options, rules, wins, pause flag, both players' life and all button maps, and the throw-break lookahead
when that rule is on. The sequence number 0x10000 stands for the session start, and m for match m.

The game's own button map is the same on both sides and never changes: a session refuses to start with another one
(`initial_mapping_table_mismatch`) and checks it on every tick. A player's button choices from Settings are applied to the controller before
the game reads it, so two players may have different ones.
