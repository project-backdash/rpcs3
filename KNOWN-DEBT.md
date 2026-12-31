# Known debt

[CHECKS.md](CHECKS.md) lists what CI runs. The [porting guide](docs/porting.md) maps the dependencies on RPCS3.

## Upstream files with large changes

These upstream source and build files have at least 100 lines added and deleted in total
(`git diff --numstat --no-renames --diff-filter=M 47599599a4 HEAD`, excluding documentation and binaries).
Check each by hand when merging upstream. [SOURCE.md](SOURCE.md#changed-upstream-files) lists every changed upstream file.

| File | Why the change is in the file |
|---|---|
| `rpcs3/Emu/RSX/VK/VKShaderInterpreter.cpp` | Interpreter variants are built on their own thread, recorded and built again before play |
| `rpcs3/Emu/GDB.cpp` | Client failures return a status instead of throwing; a client that leaves takes its breakpoints with it |
| `rpcs3/Emu/RSX/VK/VKPresent.cpp` | A refused or lost swapchain gets a bounded number of retries; presented frames are named for the session |
| `rpcs3/Emu/System.cpp` | Checkpoint identity, the launcher's stop during boot, whether a savestate may load and the close of a session |
| `rpcs3/Emu/RSX/Overlays/overlay_fonts.cpp` | More scripts, bundled fonts, and pages that no font file covers |
| `rpcs3/Emu/Cell/PPUThread.cpp` | The session's callbacks at the frame addresses, clock reads and stores that bypass page protection |
| `rpcs3/Emu/CPU/CPUThread.cpp` | A separate pause for saving state and the handling of sleeping SPUs |
| `rpcs3/Emu/Cell/Modules/cellSaveData.cpp` | Keeping the previous save after a short write and handling the game's shop |
| `rpcs3/Emu/Cell/PPUModule.cpp` | Executable identity, guest layout, probe sites and pinned HLE registrations |
| `rpcs3/Emu/RSX/Core/RSXDisplayEngine.cpp` | Frame pacing and identification of game flips |
| `rpcs3/Emu/savestate_utils.cpp` | Savestate names, checkpoint versions and calls under the HLE lock |
| `rpcs3/Input/pad_thread.cpp` | Controller ports and assignment of sides |
| `rpcs3/rpcs3.cpp` | Questions answered without a boot, the boot watch, Unicode arguments and the error window's own process |
| `rpcs3/Emu/Cell/lv2/sys_rsx.cpp` | Flip completions of the supported game are counted; the context lock is released before an event is sent |
| `rpcs3/Emu/RSX/GL/GLPresent.cpp` | Clip readback and the 4:3 picture |
| `rpcs3/Emu/Audio/XAudio2/XAudio2Backend.cpp` | The default device follows the Windows output route |
| `rpcs3/Emu/RSX/VK/VKGSRender.cpp` | Waiting for a program or its interpreter variant, and one pipeline cache for each depth format |
| `rpcs3/Emu/RSX/VK/vkutils/swapchain.cpp` | Full-screen exclusive mode, the on-screen check's copy and the present mode |
| `rpcs3/rpcs3qt/gs_frame.cpp` | Hosting in the launcher's window, the in-game menu's keys, the display rate and a fast close |
| `Utilities/File.cpp` | Writes and replacements that report a failure, and an isolated profile folder on Linux |
| `rpcs3/util/logs.cpp` | A log that cannot be written is reported and no longer ends the process |
| `rpcs3/Input/keyboard_pad_handler.cpp` | Opposite directions read as neutral, and keys are forgotten when the window loses the focus |
| `rpcs3/rpcs3qt/main_window.cpp` | The file pickers share one pause of the running game, and a firmware or package install returns whether it worked |
| `rpcs3/emucore.vcxproj`, its `.filters`, `rpcs3/rpcs3.vcxproj.filters`, `rpcs3/Emu/CMakeLists.txt` | They name the fork's own files |

Also check `rpcs3/Emu/Cell/PPUTranslator.cpp`. Its smaller diff pulls in `Emu/PBD/emulator/game/pbd_ppu_translation.inc`
for callbacks in recompiled code, function probes and an optional fast path for two copy loops.

## Code

- Old replays must keep playing, so persisted names stay: the `draft` schema names and required-false status
  markers in replay and capsule records, JIT and import names, the cache key, file headers, wire magics, JSON schemas,
  the GDB feature and the checkpoint compatibility key ([compatibility-identifiers.md](docs/compatibility-identifiers.md)).
- Many calls still take the whole `rollback_engine`.
  The signatures alone tell you little about which session state each step can change.
- Several headers still define non-template functions.
- A menu press in Practice can open any page, start a dummy move or restart the fight. That leaves
  `practice_control_steps` with access to all of `practice_state`. Loading a recording set saves the whole profile,
  so the recording code also depends on unrelated settings.
- The settings menu, session wait, versus input and notices exchange state through one struct per header instead of
  references passed through upstream Qt, pad and RSX code.
- Core rules still read the game's guest addresses and RPCS3 checkpoint formats.
- `keyedDraws` names a rule that is gone. The emulator still includes `false` in the digest of a set's options and
  in its spectator settings. A spectator manifest with an input policy that requests `true` is refused.
- `cpu_thread` has 16 bytes that nothing uses. The names of compiled PPU objects carry the offset of `state`, so every
  player would have to compile the game again without them. They go with the next change to those names.
- On Windows and Linux, `game-presentation.jsonl` needs absolute paths for both `PBD_TICK_PROBE_PAGES` and
  `PBD_TICK_PROBE_OUTPUT`. An online set without those paths leaves no such record of its frames and keys.

## Safety and correctness

- Page protection catches only the first write to each protected guest page in a frame. Outside the fixed capture,
  if another thread writes first, the fault journal misses any later changes the main thread makes to that page.
  If the main thread writes first, the restore puts the page back except for excluded ranges. That can undo a later
  write by another thread. A page that has two writers and needs its undo must be in the fixed set. The correction
  journal counts first writes by other threads (`fault_foreign`) and first writes by the owner after another thread
  wrote first in an earlier tick (`fault_shared`). It cannot see a second writer in the same tick. The peers compare
  hashes of selected regions. A missed write outside those regions can go undetected.
  [rollback-memory.md](docs/design/rollback-memory.md#catching-the-other-writes) has the details.
- State hashes that never arrive do not end a session. They are counted, and the log warns when none of a segment was
  compared.
- A reseed of the random generator that a repeated frame comes to is left out and only counted in `fn-probe-summary.json`.
  The two games could then draw different numbers. No correction should reach one, because the reseeds run while a scene
  loads in lockstep.
- The rollback checkpoint leaves out the main thread's vector denormal mode (`nj` and `jm_mask`). A correction relies
  on the game keeping that setting during play.
- An online correction waits briefly for busy guest locks, then can proceed with them held. After a forced restore it
  skips that wait until it sees the locks free again.
- The voice history check refuses a correction with `voice_foreign_claim_rewound` if another thread held a voice
  lease at capture or entered or left one since. A restore could rewind the shared voice pool while that thread
  continues. The last slot address alone cannot rule out other claims or changes to shared data, so the check can
  refuse a restore even when that slot lies outside the pages being restored.
  `fn-probe-summary.json` counts these refusals. The rule runs only with
  `PBD_VOICE_CLAIM_LOCK=1`. It is off in the emulator unless the launch settings enable it. Check that setting for the
  particular Practice, spectator, replay or online run.
- A correction that goes back across a change of the game's memory map is only noted in the log and in its row. The old bytes
  could then land in memory that belongs to something else.
- Some replay data goes into guest memory without a separate range check for every word. This includes values in
  camera and actor records. The possible positions, timers and flags the game can leave there have yet to be
  fully established. The reader checks references into fighter data separately.
  [Limits of validation](docs/design/game-start-capsule.md#limits-of-validation) describes which fields are checked.

## What players notice

- The dialog after a takeover mentions saving the situation to Practice, which is unavailable
  (`pbd_replay_viewer_menu.cpp`). The project uses both “spectate” and “watch” for the same activity. The overlay
  says “Stop Watching” (`pbd_spectator_overlay.cpp`).

## Tests

- Test fixtures reach private state through friends in `pbd_rollback_session.h`, `pbd_write_capture.h`, `pbd_practice_state.h`,
  `pbd_direct_match.h`, `pbd_input_live.h`, `rpcs3/Input/pbd_controller_ports.h` and `rpcs3/Emu/System.h`.
- In `held_match_test.cpp` the five cases that pair through a Windows named pipe still run only on Windows.
  Linux also covers the held game's page size, boot counters, start and bind refusals, and adoption by a watcher
  when GoogleTest supports death tests.
- The tests that take a correction to its end use a stand-in for the game. It has one thread, no sound, no renderer and no
  compiled PPU code, and none of its corrections crosses a load. `throw_break_link.h` still models the loop of two PCs, to
  try many links and delays.
- The [Windows job](.github/workflows/pbd-checks.yml) runs twelve selected diagnostic cases after the player tests.
  The Linux diagnostic job runs the PBD suites available on Linux.
- Core runs under a memory checker and a thread checker (`.github/workflows/pbd-memory-checks.yml`). The code that needs the
  emulator runs under the memory checker in `.github/workflows/pbd-checks.yml` on Linux with leak detection off
  (`PBD_MEMORY_CHECK`). Its build
  with the thread checker (`PBD_THREAD_CHECK`), which also covers the thread that receives packets, is run by hand. Neither
  checker sees the platform code for Windows.
- The automated tests do not establish that two real games at different resolutions stay in sync.

## Platforms

- Linux has no raw keyboard, clip encoding or audio identity, and does not measure the processor time, memory, handles and
  threads in use.
  [platform-dependencies.md](docs/platform-dependencies.md) says for each service what both systems have.
- Code outside `platform/` also asks which system it runs on, such as the environment snapshot, the session setup, the
  peer steps and the stall metrics.
- A macOS build for Intel or Apple silicon needs key delivery, route selection, process and window control,
  input handling and packaging.
- Corrections and fast replay takeover need a host with 4 KiB pages. Protection covers a whole host page, so on a larger one the first
  write would release neighbours whose old bytes were never saved. Setting up undo capture then fails with
  `undo_host_page_size`. A port must save every guest page of the host page before it releases the protection.
