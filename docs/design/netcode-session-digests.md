# Loading-screen exits and session digests

Two games that differ in a value the fight reads would drift apart much later. The session keeps the loading screens equally long and
compares the state before each fight, so that a difference ends the session where it arises. Both peers send their values in every
datagram; each compares as soon as it has both.

## Loading-screen exit

Code: `rpcs3/Emu/PBD/emulator/session/pbd_exit_gate.cpp` and the probe in `rpcs3/Emu/PBD/emulator/game/pbd_function_hook_gates.cpp`.
It is on for every set and for a game held ready for one. `PBD_SESSION_EXIT_GATE=0` turns it off.

The loads before the VS screen (scene 8) and before the battle (scene 12) end on the first frame on which their files are ready. That
depends on disk speed, and objects already tick there. With the gate both screens end on the same boundary:

1. A function probe records the first boundary at which the screen's last readiness test finds its file ready.
2. Both peers exchange that boundary.
3. Until 8 boundaries after the later of the two, the test is made to fail: the file's state word is changed for that one call and put
   back after it.

The loader of a rematch is held in the same way. Each peer's boundary is fixed when it is first sent, and an open gate stays open for its
screen. If the other peer is not ready within 60 seconds, the session ends with `session_exit_gate_timeout`. In a set that can
[recover its path](native-network-recovery.md#when-recovery-starts-and-ends) that takes 90 seconds, and the fault is `peer_recovery_timeout`.

## Compared state

| Digest | When | Covers | Fault |
|---|---|---|---|
| Setup | session start | the segment digest below, the game's save image, both player records and the CPU the code is compiled for | `session_setup_mismatch` |
| Segment | each segment, after its synchronization | picks, cursors, random panels, stage, frame counter, unlocks, seed | `session_segment_state_mismatch` |
| Stage | each match start | how many mob controllers were made outside the battle, and each one's random flee radius | `session_stage_mismatch` |
| Options | session start and each match start | the values that shape a fight, see below | `session_options_mismatch` |

- `session_digests` in `rpcs3/Emu/PBD/core/peer/pbd_peer_announcements.h` keeps both PCs' digests and is the one place that compares them.
  Either PC may be the first to reach a segment or a match.
- The build is not compared. The packets hold a protocol version and no [build family](../pbd-build-family.md): the launcher lets two
  players meet only when both emulators are of one family, and it is the only one to check that.
- A segment or options digest that could not read all of its memory is not taken, so an unread value is never compared. At the
  session start the held game reads it again; later the next segment or match does.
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
