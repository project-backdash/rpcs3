# Memory and drawing during rollback

[ARCHITECTURE.md](../../ARCHITECTURE.md#what-a-checkpoint-holds) says what a checkpoint holds and what it leaves out. This page names the memory a
rewind never writes, how the other writes of a step are caught, and which drawing a repeated step leaves out. A step is
[one frame of the session](../../ARCHITECTURE.md#words-for-a-frame).

## Memory a rewind leaves alone

The lists stand in `rpcs3/Emu/PBD/core/game/pbd_game_addresses.h`, with every address.

| Entries | What they are |
| --- | --- |
| `write_exclusions`: | 8 ranges, for every checkpoint |
| 1 | The two rings of pad samples and their counter, from `input_ring` on. The input thread of the game writes them. |
| 1 | The geometry request manager, from `geometry_manager` on. The graphics worker still follows the links in it. |
| 1 | A sum of measured times |
| 5 | Bytes that change while the main thread stands still, so other threads own them |
| `checkpoint_exclusions`: | 34 ranges, for checkpoints of the direct policy |
| 15 | The game's light mutexes, `lwmutexes`, 24 bytes each |
| 1 | The number that the game and the RSX count frames with, `rsx_handshake` |
| 18 | Sound, the input thread's copy of the pads, and SPURS |

Every step saves the 616 pages of `static_ranges` whole. A rewind writes them back without these ranges, because other threads own the bytes and
have moved on. The same ranges are left out of the pages described next.

## Catching the other writes

Source: `rpcs3/Emu/PBD/emulator/rollback/pbd_write_capture.h` and `pbd_undo_capture.h`.

All other pages the game may write are made read-only at the start of a step. The first write to one stops in the fault handler. It saves the
page into the entry of this step, makes it writable again and lets the write happen.

- Only the usual mapping of guest memory is protected. The emulator's second mapping (`vm::g_sudo_addr`) stays writable. The session itself writes
  through it and never stops on its own pages. Emulator code that uses it, such as copies by the RSX, is not caught.
- The handler asks for these pages before the RSX and the game's own page faults are looked at. A page the session did not protect goes on to
  them as before.
- Only the first write to a page in a step is seen, so the thread that writes first decides what happens to the writes after it:

  | First writer | What is done | What a rewind does |
  | --- | --- | --- |
  | Another thread | The page is released without a copy, and it is noted. | Nothing written to the page in that step is undone, also not later writes of the main thread. Saving the page would take back what the other thread did; the music decoder then reads broken data. |
  | The main thread | The page is saved. | The whole page goes back, without the ranges above. What another thread wrote to it later in that step goes back too, and nothing notes that write. |

  A page that needs its undo although other threads write it belongs in `static_ranges`. Bytes that must stay belong in the lists above.
  `tick-correction.jsonl` names the pages to look at; see [diagnostic-records.md](../diagnostic-records.md#pages-with-two-writers).
- An entry has room for 512 pages, and for 4,096 while a replay can be taken over. A step that writes more cannot be taken back.

Never made read-only:

| Memory | Reason |
| --- | --- |
| Below `0x10000`, `0xC0000000` to `0xCFFFFFFF`, and from `0xE0000000` | Video memory and the SPUs, not the game's data |
| The RSX's report labels, DMA control and the megabytes its command queue is in | The renderer reads and writes them |
| Memory mapped for the RSX, except `checkpoint_io_allowed` (4 ranges) | The same. The four ranges hold data of the game. |
| `undo_deny` (3 ranges) and the data of the firmware module `cellGcm_Library` | Among them the state of commands the RSX has already taken |
| Stacks of other threads | They are not rewound |

When that module's data cannot be found, the session does not start: `undo_deny_module_data_not_found`.

## When the memory map changes

A map, an unmap or a change of protection replaces the protection of the pages. `write_capture::remapped` protects them again and notes the
change. A rewind puts bytes back but not the map, so it could write an old page into memory that belongs to something else by then.

Nothing in the code keeps the game from doing this in a fight, where corrections run, but it does not seem to: in the records of three online
sessions with 3,611 corrections, none of the 130 changes fell into the steps of a correction. A correction that does go back across a change is named
in the log and has `remapped_in_window` set in its row. It fails and ends the session when a page to restore is gone or read-only; otherwise the
checksums of the confirmed steps show whether the games still agree. A takeover can go back much further and refuses such a moment with
`mapping_changed`.

## Why the copy comes before the wait

Source: `tick_dispatch::entry_stage` in `rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_tick.cpp`.

A step first takes its checkpoint. Then it waits for the inputs of the other computer, and a wrong prediction takes the game back to an earlier
step. A rewind reads only the entries of the steps before the current one. The copy just taken is thrown away, and the step is copied again when the
repeated steps reach it. The order stays for these reasons:

- Taking the checkpoint also points the fault handler at the entry of the new step. From then on no other thread can add a page to an entry
  that the rewind reads.
- The static pages and the read-only marks must be of the same moment. Other threads of the game run on during the wait. After it, the static
  pages would hold bytes of a later moment, and pages those threads wrote during the wait would be read-only again. A later rewind to this step
  would put other bytes back than it does now.
- Where a step has to wait, the copy takes none of the time after the input has arrived.

The price is one copy for every rewind. A page that another thread writes first during the wait is also released for the whole step, as the table
above says, so later writes of the main thread to it in that step stay.

## Locks of the game

Source: `rpcs3/Emu/PBD/emulator/rollback/pbd_correction_memory.cpp`.

Before memory is replaced, the session looks at fifteen light mutexes and one kernel mutex of the game. If one is taken, it waits up to 30 ms.
Between two looks the game's main thread lets go of its share of the emulator's lock on guest memory. The thread that holds the mutex may be at
an exclusive store, and such a store waits for every running thread's share.
After that a session between two computers goes on and writes down which locks were busy (`locks_forced`). It does not wait again while the
same locks stay busy. Going on is possible because the lock words are never rewound. The checksums of confirmed steps show whether the two games
still agree. A test run without an opponent stops instead.

## Drawing left out of repeated steps

Source: `rpcs3/Emu/PBD/core/session/pbd_session_policy.h`. The picture of a repeated step is never shown, so most of its drawing is not needed.
A routine may be left out only if the game's state and its random numbers stay as they would be with it.

| List | What it draws | Left out |
| --- | --- | --- |
| `replay_draw_skips` | Shadows | In every repeated step |
| | Skinning of the fighters on the SPUs | In every repeated step |
| | Models of the fighters (`player_draw`) | Unless the model takes a way that draws random numbers, or cannot be told |
| | Layer of the stage (`stage_camera_draw`) | Unless the camera is in mode 2, where the next picture needs it, or on stage 34, where it sets the fog |
| `replay_fight_skips` | Ten routines: further layers, and handing over the crowd | Only while a round is fought |

Outside the fight the ten routines write values that the game reads, so they run. The crowd's random numbers are drawn before the point that is
left out.

Hit sparks are not in the list. Their drawing also moves the spark on, and a repeated step without it would show the spark start again.

A start from nothing, a game held ready and a hidden preparation all compile the game with the same places where drawing can be left out. They
therefore find the same compiled code, and both computers run the same.
