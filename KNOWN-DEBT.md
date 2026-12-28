# Known debt

One entry per open item. [CHECKS.md](CHECKS.md) lists what CI runs.

## Upstream files with large changes

These are the upstream source files in which the fork changes 100 lines or more. A merge from upstream has to look at each
of them by hand. [SOURCE.md](SOURCE.md#changed-upstream-files) lists every changed file.

| File | Why the change is in the file |
|---|---|
| `rpcs3/Emu/RSX/VK/VKShaderInterpreter.cpp` | Interpreter variants are built on their own thread, recorded and built again before play |
| `rpcs3/Emu/GDB.cpp` | Client failures return a status instead of throwing; a client that leaves takes its breakpoints with it |
| `rpcs3/Emu/RSX/VK/VKPresent.cpp` | A refused or lost swapchain gets a bounded number of retries; presented frames are named for the session |
| `rpcs3/Emu/System.cpp` | Checkpoint identity, the launcher's stop during boot, whether a savestate may load and the close of a session |
| `rpcs3/Emu/RSX/Overlays/overlay_fonts.cpp` | More scripts, bundled fonts, and pages that no font file covers |
| `rpcs3/Emu/Cell/PPUThread.cpp` | The session's callbacks at the frame addresses, clock reads and stores that bypass page protection |
| `rpcs3/Emu/Cell/PPUTranslator.cpp` | The same callbacks in recompiled code, function probes and an optional fast path for two copy loops |
| `rpcs3/rpcs3.cpp` | Questions answered without a boot, the boot watch, Unicode arguments and the error window's own process |
| `rpcs3/Emu/Cell/lv2/sys_rsx.cpp` | Flip completions of the supported game are counted; the context lock is released before an event is sent |
| `rpcs3/Emu/RSX/GL/GLPresent.cpp` | Clip readback and the 4:3 picture |
| `rpcs3/Emu/Audio/XAudio2/XAudio2Backend.cpp` | The default device follows the Windows output route |
| `rpcs3/Emu/RSX/VK/VKGSRender.cpp` | Waiting for a program or its interpreter variant, and one pipeline cache for each depth format |
| `rpcs3/Emu/RSX/VK/vkutils/swapchain.cpp` | Full-screen exclusive mode, the on-screen check's copy and the present mode |
| `rpcs3/rpcs3qt/gs_frame.cpp` | Hosting in the launcher's window, the in-game menu's keys, the display rate and a fast close |
| `Utilities/File.cpp` | Writes and replacements that report a failure, and an isolated profile folder on Linux |
| `rpcs3/emucore.vcxproj`, its `.filters`, `rpcs3/Emu/CMakeLists.txt` | They name the fork's own files |

## Code

- Old replays must keep playing, so persisted names stay: the `draft` schema names and required-false status
  markers in replay and capsule records, JIT and import names, the cache key, file headers, wire magics, JSON schemas,
  the GDB feature and the checkpoint compatibility key ([compatibility-identifiers.md](docs/compatibility-identifiers.md)).
- `rollback_engine` is very large. A session's set-up, a boundary and a tick (`boundary`, `tick_call`), the views of the
  lobby, the peer link, confirmed rows, segment agreement, playing, spectating and replaying, and the diagnostic hooks take
  the whole of it. They end the run, which needs all of it, or hand out the parts that the smaller steps take. A checkpoint
  restore takes it too, for a diagnostic build's hook.
- About 50 of the 450 headers still hold functions of more than six lines that are no templates, about 650 lines in all. A header
  should declare, and define only templates, constants and functions of a few lines. Most of what is left runs on a tick, for
  a packet or for a draw, where a call costs time; the rest is short. `platform/pbd_peer_endpoint.h` holds the most, 42 lines.
- Practice spans about 160 files. `practice_state` is made of parts with types of their own, and opening and closing the
  pause menu, its cursor, the mouse on it, the calls into the game, a waiting restart, the move list, the dummy's work, the end
  of a take, each settings page and Practice's memory name the ones they use. Loading a recording set ends in a save of the
  whole profile, so the Defense page and the recording sets hold every setting that is kept. `practice_control_steps` still
  holds all of `practice_state` for the pad's steps through the menu, Restore Defaults, restarts, lessons and what the overlay
  is given: a press there can open any page, restart the fight or leave Practice. Starting Offense's routine and a rewind
  cross the parts and stay in `practice_steps`. The dummy's native route reads the whole of `practice_state` for
  `dummy_route()`.
- The settings menu, session wait, versus input and notices exchange state through one struct per header instead of
  references passed through upstream Qt, pad and RSX code.
- Core rules still read the game's guest addresses and RPCS3 checkpoint formats.
- `keyedDraws` names a rule that is gone. The launcher still writes and reads the field, always false, and the digest of a
  set's options still includes it.
- `cpu_thread` has 16 bytes that nothing uses. The names of compiled PPU objects carry the offset of `state`, so every
  player would have to compile the game again without them. They go with the next change to those names.
- `game-presentation.jsonl` is written only in Practice. An online set gives it no folder, so the launcher's summary of a set
  cannot say how its frames and keys travelled.

## Safety and correctness

- Only the first write to a guest page in a frame is seen. If it comes from another thread, a correction cannot take the page
  back, nor what the main thread wrote to it later. If it comes from the main thread, the whole page goes back, with what
  another thread wrote to it later. A page that has two writers and needs its undo must be in the fixed set. The correction
  journal counts first writes by other threads (`fault_foreign`); a page that another thread only writes second is counted
  nowhere. A wrong result shows as a hash mismatch, which ends the session.
  [rollback-memory.md](docs/design/rollback-memory.md#catching-the-other-writes) has the details.
- State hashes that never arrive do not end a session. They are counted, and the log warns when none of a segment was
  compared.
- A reseed of the random generator that a repeated frame comes to is left out and only counted in `fn-probe-summary.json`.
  The two games could then draw different numbers. No correction should reach one, because the reseeds run while a scene
  loads in lockstep.
- A checkpoint leaves out the main thread's denormal mode. A correction relies on the game not changing it during play.
- An online correction that finds a guest lock held waits a short time and then goes on while the lock is held.
- A correction ends the session with `voice_foreign_claim_rewound` when a thread other than the main one took or gave back a
  sound voice after the checkpoint. The memory that says which voices are taken would go back while that thread, which does
  not go back, goes on with its own. The rule asks for no more than the time of the claim. It could let a correction through
  when the voice lies in no page that goes back. `fn-probe-summary.json` counts these ends. The rule runs only with
  `PBD_VOICE_CLAIM_LOCK=1`. The launcher sets it in Practice, watching and replays, and in an online match only when its
  voice lock setting is on, which it is not by default.
- A correction that goes back across a change of the game's memory map is only noted in the log and in its row. The old bytes
  could then land in memory that belongs to something else. In the records of three online sessions no correction did so.
- Some values of a replay go into the game's memory without a limit, most of them positions, timers and flags in the camera
  block and the actor records. None of them is known to serve as an address or as a place in a table before the game sets or
  checks it again. Which floats and timers the game itself can leave there is not worked out.
  [game-start-capsule.md](docs/design/game-start-capsule.md#values-that-are-not-checked) says what the game does with each.

## What players notice

- Some words are wrong. The dialog after a takeover speaks of a save to Practice that is not available. A spectator reads both
  "spectate" and "watch" for the same thing.

## Tests

- Test fixtures reach private state through friends in `pbd_rollback_session.h`, `pbd_write_capture.h`, `pbd_practice_state.h`,
  `pbd_direct_match.h`, `pbd_input_live.h`, `rpcs3/Input/pbd_controller_ports.h` and `rpcs3/Emu/System.h`.
- `held_match_test.cpp`, the wait of a loaded game for its match, runs only on Windows. It uses Windows calls for the pipe that
  hands over the set's key, for the free port and for clearing the switches of the test's process.
- The tests that take a correction to its end use a stand-in for the game. It has one thread, no sound, no renderer and no
  compiled PPU code, and none of its corrections crosses a load. `throw_break_link.h` still models the loop of two PCs, to
  try many links and delays.
- The tests run in the diagnostic flavour only on Linux, so their parts for both that flavour and Windows are never run.
- Core runs under a memory checker and a thread checker (`.github/workflows/pbd-memory-checks.yml`). The code that needs the
  emulator runs under the memory checker there too, on Linux and without its search for leaks (`PBD_MEMORY_CHECK`). Its build
  with the thread checker (`PBD_THREAD_CHECK`), which also covers the thread that receives packets, is run by hand. Neither
  checker sees the platform code for Windows.
- Mixed-resolution matches are untested.

## Platforms

- Linux has no raw keyboard, clip encoding or audio identity, and does not measure the processor time, memory, handles and
  threads in use.
  [platform-dependencies.md](docs/platform-dependencies.md) says for each service what both systems have.
- Code outside `platform/` also asks which system it runs on, such as the environment snapshot, the session setup, the
  peer steps and the stall metrics.
- A macOS build for Intel or Apple silicon needs key delivery, route selection, process and window control,
  input handling and packaging.
- Rollback needs a host with 4 KiB memory pages. Write protection covers a whole host page, so on a larger one the first
  write would release neighbours whose old bytes were never saved. A session on such a host is refused with
  `undo_host_page_size`. A port must save every guest page of the host page before it releases the protection.
