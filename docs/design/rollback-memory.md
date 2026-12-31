# Memory and drawing during rollback

[ARCHITECTURE.md](../../ARCHITECTURE.md#checkpoint-contents) says what a checkpoint holds and what it leaves out. This page names the memory a
rewind never writes, how the other writes of a step are caught, and which drawing a repeated step leaves out. A step is
[one frame of the session](../../ARCHITECTURE.md#words-for-a-frame).

## Memory a rewind leaves alone

The ranges are in `rpcs3/Emu/PBD/core/rollback/pbd_rewind_ranges.h`.

| Entries | What they are |
| --- | --- |
| `write_exclusions`: | 8 ranges, for every checkpoint |
| 1 | Pad sampling area from `input_ring - 4` up to but excluding `input_counter` |
| 1 | The geometry request manager, from `geometry_manager` on. The graphics worker still follows the links in it. |
| 6 | Other fixed intervals listed by address in `write_exclusions` |
| `checkpoint_exclusions`: | 34 ranges, for checkpoints of the direct policy |
| 15 | The game's light mutexes, `lwmutexes`, 24 bytes each |
| 1 | The number that the game and the RSX count frames with, `rsx_handshake` |
| 18 | Sound, pad sampling, SPURS, the tail of the effect pool and the end of the file-request free list |

Each step saves the 616 pages of `static_ranges` whole. Restore skips the applicable exclusions
in both the fixed pages and the pages below.

## Catching the other writes

Source: `rpcs3/Emu/PBD/emulator/rollback/pbd_write_capture.h` and `pbd_undo_capture.h`.

At the start of a step the session marks eligible pages read-only. A fault on the first write identifies the writer
and releases the page. The second mapping (`vm::g_sudo_addr`) stays writable. Reservation stores and `dcbz`
report their writes explicitly. Other writes through that mapping can go unseen.

- The handler asks for these pages before the RSX and the game's own page faults are looked at. A page the session did not protect goes on to
  them as before.
- Only the first write to a page in a step is seen, so the thread that writes first decides what happens to the writes after it:

  | First writer | What is done | What a rewind does |
  | --- | --- | --- |
  | Another thread | The page is noted and released without a copy. | All writes to this page in this step remain, including later writes by the main thread. |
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

## Memory map changes

A map, an unmap or a change of protection replaces the protection of the pages. `write_capture::remapped` protects them again and notes the
change. A rewind puts bytes back but not the map, so it could write an old page into memory that belongs to something else by then.

A correction across a map change logs the crossing and sets `remapped_in_window`. It continues unless the restore
itself fails, for example when a required page is gone or read-only. Confirmed checksums compare only selected
regions. Takeover refuses a crossing with `mapping_changed`.

## Checkpoint timing before input waits

Source: `tick_dispatch::entry_stage` in `rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_tick.cpp`.

A step first takes its checkpoint. Then it waits for the inputs of the other computer, and a wrong prediction takes the game back to an earlier
step. A rewind reads only the entries of the steps before the current one. The copy just taken is thrown away, and the step is copied again when the
repeated steps reach it. The order stays for these reasons:

- Taking the checkpoint also points the fault handler at the entry of the new step. From then on no other thread can add a page to an entry
  that the rewind reads.
- The static pages and the read-only marks must be of the same moment. Other threads of the game run on during the wait. After it, the static
  pages would hold bytes of a later moment, and pages those threads wrote during the wait would be read-only again. A later rewind to this step
  would put other bytes back than it does now.
- The copy runs before the boundary waits for peer input.

The price is one copy for every rewind. A page that another thread writes first during the wait is also released for the whole step, as the table
above says, so later writes of the main thread to it in that step stay.

## Locks of the game

Source: `rpcs3/Emu/PBD/emulator/rollback/pbd_correction_memory.cpp`.

Before memory is replaced, the session looks at fifteen light mutexes and one kernel mutex of the game. If one is taken, it waits up to 30 ms.
Between two looks the game's main thread lets go of its share of the emulator's lock on guest memory. The thread that holds the mutex may be at
an exclusive store, and such a store waits for every running thread's share.
After that a session between two computers goes on and writes down which locks were busy (`locks_forced`). It does not wait again while the
same locks stay busy. The lock words are never rewound. A test run without an opponent stops instead.

## Drawing left out of repeated steps

Source: `rpcs3/Emu/PBD/core/session/pbd_session_policy.h`, with the lists of the supported executable under `session` in
`rpcs3/Emu/PBD/core/game/pbd_executable_profile.h`. The picture of a repeated step is never shown, so most of its drawing is not needed.
A routine may be left out only if the game's state and its random numbers stay as they would be with it.

| List | What it draws | Left out |
| --- | --- | --- |
| `replay_draws` | Shadows | In every repeated step |
| | Skinning of the fighters on the SPUs | In every repeated step |
| | Models of the fighters (`player_draw`) | Unless the model takes a way that draws random numbers, or cannot be told |
| | Layer of the stage (`stage_camera_draw`) | Unless the camera is in mode 2, where the next picture needs it, or on stage 34, where it sets the fog |
| `fight_draws` | Ten routines: further layers, and handing over the crowd | Only while a round is fought |

Outside fights the emulator skips none of these ten routines. Hit sparks are outside both lists.
Matching skip lists allow reuse of [compiled objects](ppu-object-names.md) when the other inputs to their names match.
