# Architecture

PBD is RPCS3 with rollback netplay, lobby sets, replays, spectating and Practice for one game (NPUB30009). The
launcher, which has a repository of its own, chooses the mode, settings, peer and controls; this process runs the
game, the rollback and the session. [SOURCE.md](SOURCE.md) lists the upstream files that the fork changes.

## Layout

The fork's code is under `rpcs3/Emu/PBD/`. Paths below that start with `core/`, `emulator/` or `platform/` are in it.

- `core/` holds rules, codecs and game policies. Of RPCS3 it includes only `util/types.hpp`, the bundled SHA-256
  (`Crypto/sha256.h`) and `Crypto/utils.h`, which wipes a used key, and beside them zstd. Many files still use the game's
  guest addresses and byte order through a memory callback.
- `emulator/` connects those rules to RPCS3: guest memory, PPU and SPU state, RSX and the system object. The session,
  input placement and corrections live here.
- `platform/` holds the native implementations: environment, files, sockets, key delivery, input, window, clips and
  audio. `pbd::platform::query` says which of seven services the build has, such as sockets, the game window and clips.

`core/` and `emulator/` have the same areas, except `stats` and `util`, which are only in `core/`:

| Area | Contents |
|---|---|
| `rollback` | Checkpoints, undo capture, corrections, the session that drives a frame |
| `peer` | Messages, authentication, endpoints, timing, recovery |
| `replay` | Per-game recordings and playback |
| `practice` | Practice mode |
| `match` | Lobby sets, offline Versus, rematches, stage and character rules, spectating |
| `customs` | Custom looks and the costume editor |
| `input` | Controllers and scripted input |
| `display` | Presentation, in-game settings, overlay models, clips |
| `game` | Guest addresses and digests checked against the loaded game |
| `session` | One run from boot to exit: options, records, health, sound |
| `stats` | Rows of what the fighters did, for statistics |
| `util` | JSON, environment switches, host information |

Code that extends one upstream subsystem stays beside it: pad handlers in `rpcs3/Input`, the reading of the guest's pads
in `rpcs3/Emu/Cell/Modules`, presentation in `rpcs3/Emu/RSX/VK/pbd_present.cpp`, overlays in
`rpcs3/Emu/RSX/Overlays/pbd` and the game window in `rpcs3/rpcs3qt`.

Upstream's own files ask `pbd::supported_title::running()` before they act for a session, so no other game gets netplay,
rollback, Practice or a changed picture. Another game still does not run exactly as in upstream. These changes reach every
game. Changes that only write to the log are left out:

- PPU: the functions RPCS3 implements itself keep [one fixed order](docs/pbd-hle-order.md), and compiled code has
  [file names of its own](docs/design/ppu-object-names.md).
- RSX: the instruction cache ends before a jump or a call. The vertex interpreter reads the operands of an instruction in
  one place, with the same results.
- Vulkan: only a few states of the shader interpreter are built before the game starts. The others are built on a thread of
  their own, and a draw waits for its program or its variant. The shader cache of a graphics card without D24S8 has a folder
  of its own.
- Swapchain: a refused or lost one is made again. One that the driver calls suboptimal while the window stays the same is
  replaced twice at most. Exclusive full screen is asked for only when the device supports it.
- Overlays: the glyph pages of the fonts, their upload and the languages they cover.
- Sound: XAudio2 and Cubeb leave a change of the default device to Windows.
- Input: opposite directions held on a keyboard read as neutral, and keys that were held when the window lost the focus are
  forgotten. SIGINT and SIGTERM end the program also while SDL is in use.
- Window: a saved position or size that no longer fits the screen is moved or made smaller.
- Savestates: a thread that compresses one gets its buffers before it starts.
- Debugger: failures of the GDB server end its connection and not the process, and a game that was running goes on when the
  debugger leaves.
- Failures of the log and of some other file writes are reported and no longer end the process.
- On Windows the program asks for full speed while its window is in the background, and paths on the command line may hold
  any character. It starts also when Windows refuses to keep a share of the memory for it, and it accepts the Visual C++
  runtime from its own folder.
- `--installpkg` without a window returns 1 when the installation fails. Messages about folders, the clock and a debugger go
  to the standard error stream. On Linux `RPCS3_CONFIG_DIR` can name the folder for
  settings, caches and logs, with a slash at its end.

Core calls some functions it does not define: the native services in `platform/`, SHA-256 and zstd, the scripted pad
(`emulator/input/pbd_scripted_pad.cpp`), the thread's cycle count (`platform/pbd_host_metrics.cpp`) and the extra vertical
blank of a replay (`rpcs3/Emu/RSX/RSXThread.cpp`). The [core target](docs/core-target.md) names them all, builds every core
header and links them against an example host.

## Entry points

| Area | Start here |
|---|---|
| Frame boundary and rollback | `emulator/rollback/pbd_rollback_session.cpp`, `pbd_boundary_dispatch.cpp`, `pbd_correction_execution.cpp` |
| Peer link | A match's settings, from the switches or the bind file: `core/match/pbd_match_settings.h`; `emulator/peer/pbd_peer_configuration.cpp`, `pbd_peer_session.h`, `pbd_peer_poll.cpp`, `pbd_peer_receiver.cpp`; wire codec `core/peer/pbd_peer_message.h` |
| Game callbacks | `emulator/game/pbd_fn_hook.cpp`; game identifiers in `core/game/pbd_supported_game.h` |
| Lobby sets | `core/match/pbd_set_channel.h`, `pbd_lobby_set_driver.h`; `emulator/match/pbd_lobby_session.cpp` |
| Replays | `emulator/replay/pbd_live_replay.cpp` records, `pbd_direct_match.cpp` plays; `core/replay/pbd_match_recording.h`, `pbd_replay_game_file.h` |
| Spectating | `core/match/pbd_spectator_local_channel.h`; `emulator/match/pbd_spectator_boundary_steps.h`, `pbd_spectator_session.cpp` |
| Tick rows for statistics | `emulator/game/pbd_move_observer.cpp`; the row and its ring in `core/stats` |
| Practice | `emulator/practice/pbd_practice_control_steps.h` lists the work of a tick, `pbd_practice_settings.cpp` the rows of the settings pages, `pbd_practice_panel.h` the pause menu as it opens and closes, `pbd_practice_steps.h` the parts of the dummy's recording and playback; calls into the game in `pbd_practice_native.cpp`; the models in `core/practice` |
| Input | `core/input`, `emulator/input`; `rpcs3/Input/pbd_pad_*`, `rpcs3/Emu/Cell/Modules/pbd_pad_*` |
| Display and window | `core/display`; `rpcs3/Emu/RSX/Overlays/pbd/`, `rpcs3/rpcs3qt/pbd_game_window*` |

## Words for a frame

A session runs the game frame by frame. The documents and the code have several words for that:

| Word | Meaning |
|---|---|
| Step | One frame of the session, in the documents. An `update` in file names and limits is the same. |
| Boundary | The moment a step begins, where the session stops the game. In the code a `boundary` is one call of the session, also at the later addresses of the frame. |
| Index | The number of a step. It counts from the start of the session and never goes back, although a new segment can leave numbers out. A correction runs an index again. |
| Tick | What the game computes in the step with that number: its inputs, checkpoint and hash. The input read at boundary 100 with a delay of 3 belongs to tick 103. |
| Battle frame | What the game counts itself, only in a fight. Its counters start again with every round. |
| Scene | The game's number for what it shows. 16 and 17 are the battle. |
| Segment | The steps from one alignment of the two PCs to the next. A session starts with one, and every scene change except the one between 16 and 17 starts [another](docs/design/netcode-segment-barrier.md). |

## One frame boundary

The game's main PPU thread is the owner thread. The session changes the game's memory only on it. Packets arrive on a
thread of their own (`peer_receiver::run()`, `emulator/peer/pbd_peer_receiver.cpp`), which checks and stores them for
the owner thread. The files below without a folder are in `emulator/rollback`.

1. `PPUThread.cpp` calls `pbd::rollback_session::observe()` when the main thread reaches one of the checked
   per-frame addresses. Several addresses mark stages of one frame.
2. `session_runtime::boundary::run()` (`pbd_rollback_session_run.cpp`) handles standby, set starts, peer traffic, replay
   and Practice controls, then dispatches the tick (`pbd_boundary_dispatch.cpp`).
3. At the frame's first address the tick adds a checkpoint to the ring (`pbd_tick_checkpoint.cpp`): a fixed set of guest
   pages and the owner thread's registers. While the frame runs, the first write to any other page saves that page's old
   bytes with it (`pbd_write_capture.cpp`).
4. If a received remote input differs from its prediction, the correction goes back to the checkpoint of the first wrong
   frame (`correction_steps::restore_window()`, `pbd_rollback_session_correction.cpp`). The owner thread then runs the
   frames again, up to the present, with the corrected input. `core/rollback/pbd_correction_window.h` holds where a
   correction stands.
5. At the later addresses the tick places the delayed local input and the best remote input, received or predicted,
   into the game's pad words (`tick_input::inject_input()`, `pbd_tick_input.cpp`).
6. The completed row (`pbd_boundary_completion.cpp`) goes to the record writer thread, the replay recorder and the
   spectator channel. The peer is sent the state hash of the newest confirmed frame and compares it with its own
   (`emulator/peer/pbd_state_comparison.cpp`).

A set is over for the game when its recorded result is terminal and the launcher answers that both PCs' results agree
(`emulator/match/pbd_lobby_session.cpp`). Until then the peer link stays open, so a lost last packet is sent again.

## What a checkpoint holds

A checkpoint is not a copy of the machine. It holds what one frame of the owner thread can change, because the game
computes a fight on that thread. One entry of the ring is a `ring_entry` in `emulator/session/pbd_session_samples.h`:

| Stored | How |
|---|---|
| The 616 guest pages of `game_address::static_ranges` | Copied whole at the start of the frame |
| Every other guest page the owner thread writes | Its old bytes, saved at the first write of the frame. The whole page goes back, with what another thread wrote to it after that |
| The owner thread's registers | General, floating-point, vector, condition, link, count, `XER` and `VRSAVE` |

The owner thread's clock needs no entry. The time it reads in a session is a function of the step's number, so a step
that runs again reads the same time. See [netcode-restore-clock.md](docs/design/netcode-restore-clock.md).

| Left out | Why that is safe |
|---|---|
| Sound, SPURS, locks, input sampling and the renderer's handshake | Other threads own these bytes and move on; a correction leaves them live |
| Registers of the other PPU threads and of the SPUs | Those threads are not rewound, so their registers and memory still belong together |
| Pages another thread writes first in a frame | Putting them back would undo that thread's work. A page the game needs back is in the fixed set |
| Graphics state, video memory and most memory shared with the RSX | The renderer does not go back, and the frames that run again are not shown |
| Semaphores, events and the other kernel objects | They keep their present state, and a frame that runs again makes its system calls again. This relies on each frame leaving their counts as it found them. For its wait for the vertical blank, every such frame gets a blank of its own. Nothing checks the other calls: a break shows as a stall or as different hashes |
| The owner's float status, saturation bit, denormal mode and reservation | The next frame does not read what the last one left, see `owner_context` |

The table is a claim about one game, and the running match tests it: both PCs hash the fighters, the battle state, the
input history and the random generator of each match frame and compare the confirmed hashes that arrive; a difference
that still holds in a running scene ends the set. A frame that
writes more pages than its entry may hold cannot be taken back, and a correction that needs it ends the run.

Checkpoint restore order and the excluded writes are part of correctness. Each checkpoint writer owns its exclusion
mask, ranges and write plan; `core/rollback/pbd_checkpoint_write_plan.h` selects the bytes and
`core/rollback/pbd_undo_restore.h` selects the retained preimages. [rollback-memory.md](docs/design/rollback-memory.md)
lists the exclusions.

## Threads

- The receive thread queues authenticated datagrams; the owner thread consumes them.
- The record writer reads published rows and end facts, owns the diagnostic files and looks for the stop file. It cannot
  write guest memory.
- Presentation, controller polling and window requests run on their own threads and change simulation state only
  through the owner's boundary.
- Controller polling enumerates and reads devices outside the guest pad mutex; only applying a completed report
  holds it.

The record writer captures one freeze report per stall in both builds. It waits for more than four seconds
without a boundary, excluding pauses, parked games and menu holds. Another boundary or the end of a hold
starts a new interval. The probe asks the PPU threads for their registers and waits at most 10 ms for all of them
together. It asks the RSX thread in the same way and reads guest memory without blocking.

## State owners

`pbd::rollback_session` keeps the public entry points and owns one object per mode, all in `pbd::session_runtime` and
made together by `configure()`:

| Owner | Header |
|---|---|
| `rollback_engine` | `emulator/rollback/pbd_rollback_engine.h` |
| `peer_match` | `emulator/peer/pbd_peer_match.h` |
| `replay_playback` | `emulator/replay/pbd_replay_playback.h` |
| `practice_state` | `emulator/practice/pbd_practice_state.h` |
| `spectator_state` | `emulator/match/pbd_spectator_state.h` |
| `diagnostic_state`, only in a diagnostic build, inside the engine | `emulator/rollback/pbd_diagnostic_session.h` |

- `rollback_engine` holds the configuration of its boot, the input sequence, history, checkpoints, corrections, write
  capture and the battle clock. The segments, the loading gate and the digests of the session are in it too, and so are
  the records, the match summary, the throw-break rule, the menu channel, the direct match and the reason of the end.
- `peer_match` holds the peer link (`peer_state`) and the lobby set with its held match game. `peer_state` groups what
  one part of the link changes: the transport and recovery (`link`), the receive queue (`rx`), round trips (`rtt`), time
  sync (`sync`), the live controller (`live`), `delay`, `phase`, `prediction` and `confirmation`. A step that needs only
  one or two of them takes those: the receive thread has `link` and `rx`.
- `replay_playback` holds the match recording, the replay controls and viewer, takeover and rewind.
- `practice_state` holds the dummy, the recordings, movement and the menus.
- `spectator_state` holds a watcher's channel, pace and saved presentation.
- `diagnostic_state` holds the experiments and probes.

A `session_runtime::boundary` (`emulator/rollback/pbd_boundary.h`) is one boundary call: the engine, the owners, the
owner PPU and the stage pc. Only the dispatch of a tick derives from it, because it hands out what its steps take. Every
other step takes only the owners it uses: Practice's steps (`emulator/practice/pbd_practice_steps.h`, which hands each part of
the dummy's work what it reads and writes), the in-game menu (`emulator/display/pbd_overlay_controls.h`), profiles, peer
configuration, undo capture, the record writer, the receiver.
A step ends the run with `session_runtime::finish()`, which records the end in the engine and the peer match.

Parts of a boundary have their own view of the call, which the boundary hands out:

- `replays()`, a `replay_session` (`emulator/replay/pbd_replay_session.h`): the controls, the moments kept in memory and
  the restores to them, which Practice uses for its restart too.
- `lobby()`, a `lobby_session` (`emulator/match/pbd_lobby_session.h`): the launcher's commands, what the lobby shows over
  the game, the hidden selection and the start of a set.
- `watcher()`, a `spectator_session` (`emulator/match/pbd_spectator_session.h`): a watcher's standby, its confirmed frame
  and its catch-up pace.
- `peer()`, a `peer_session` (`emulator/peer/pbd_peer_session.h`): this PC's words, the datagrams in both directions and the
  state hashes the two PCs compare.
- `readiness()`, an `input_readiness` (`emulator/peer/pbd_input_readiness.h`): which boundaries wait for the other PC's
  inputs, and which received inputs a boundary may use.
- `segments()`, a `segment_agreement` (`emulator/session/pbd_segment_agreement.h`): what the two PCs agree on before the game
  goes on, at the session's start, at each new segment and at the end of a load.
- `confirmed()`, a `confirmed_rows` (`emulator/rollback/pbd_confirmed_rows.h`): the rows that can no longer change, on their
  way to the match recording, the lobby and the trace.

From the frame's first address on, a `tick_dispatch` (`emulator/rollback/pbd_rollback_tick_dispatch.h`) runs the tick. Most
of its steps need no whole boundary. They take a `tick_call` (`pbd_tick_call.h`), the engine, the peer match, the owner PPU
and the tick's index and row, and add what else they use:

- `match_observation` (`emulator/rollback/pbd_match_observation.h`): the match's start and end, and what the lobby set and
  the recording follow of it.
- `tick_recorder` (`emulator/rollback/pbd_tick_recorder.h`): the counters, the state hashes and the checkpoint.
- `tick_input` (`emulator/rollback/pbd_rollback_tick_dispatch.h`): each port's word on its way into the game, and what the
  game made of it.
- `peer_boundary_steps` (`emulator/peer/pbd_peer_boundary_steps.h`): the wait for the other PC, the time sync and the search
  for a wrong prediction.
- `correction_steps` (`emulator/rollback/pbd_correction_steps.h`): the restore of the window and the start of its replay.

The session releases the owners in reverse: Practice (its store reset first), replay, the watcher, the peer match and
its receiver, then the engine and its record writer.

## Configuration

`pbd::configuration::environment` (`core/session/pbd_environment_snapshot.h`) is an immutable copy of the switches,
taken at process start, at every boot and after each `pbd::env::set_*`. Readers take `current()`; a session keeps the one
of its boot. A held game takes new switches for its next set in the same process, and an answer kept in a plain static
would still be the first set's. A value too costly to work out on each call therefore goes through
`configuration::decoded_switch`, once for each copy. These stay as the process started: the switches in
`configuration::fixed_names`, such as those that shape the compiled code or the window (a held game refuses a return that
changes one); whether the process began as a held game (`held_presentation::output`); and the traces and scripted pads of a
diagnostic build.
`pbd::session_mode` derives the launch kind from the copy: peer, lobby set, spectator, replay, Practice, offline play and
Customize. [environment-controls.md](docs/environment-controls.md) lists every switch.

## Flavours

The player flavour is the default. The diagnostic flavour adds `PBD_DIAGNOSTIC_BUILD` (CMake option
`PBD_DIAGNOSTIC_BUILD=ON`, MSBuild `/p:PbdDiagnosticBuild=true`). It compiles the diagnostic session, the test
switches in `core/session/pbd_diagnostic_harness.h` and fault injection probes. The player build omits both.
Both builds keep the stall reports described under [Threads](#threads). A replay refuses to start while
a switch listed in `core/replay/pbd_replay_switches.h` is set.

## Peer contract

`core/peer/pbd_peer_message.h` defines the datagram versions, offsets and byte order. An input message carries recent
local input, confirmations, frame hashes, timing echoes, segment state and exit coordination. Option and setup
digests must agree before play; an unreadable setup is refused.
[netcode-segment-barrier.md](docs/design/netcode-segment-barrier.md) and
[netcode-session-digests.md](docs/design/netcode-session-digests.md) describe scene alignment and the compared state.

`pbd_peer_auth.h` authenticates sequence and payload with a key per direction and a receive window. The launcher
delivers each set's key through a private pipe; `pbd_peer_auth_state.h` binds receive state to the key epoch, so
packets from an old set and reused sequences are refused. Only authenticated traffic can move a peer's endpoint.

Recovery arms at the peer's first valid input under the current key. Before that a wait has its own budget (180 s at
session start). Once armed, 500 ms without valid input, or 500 ms in which the peer echoes none of this side's
sends, requests a new path. [native-network-recovery.md](docs/design/native-network-recovery.md) has the details.

An input message carries the hashes of the newest frame that its sender has confirmed, and each PC compares them with its own
once it has confirmed that frame. Each state region is judged on its own: the set ends when one differs at frames at least
60 apart in a running scene, in 30 reports or more, and agrees at none from the first of them on. Since only the newest frame
travels, some frames have no report; they count neither way. The decision waits until no older report can still come, 64
frames later, so an agreement in between is heard whatever order the reports arrive in. A shorter difference, or one whose
scene is over by then, is only logged. A hash that never arrives ends nothing: it is counted, and the log warns when
none of a segment was compared.

Each peer opens the full stage list at its first boundary, before anything is saved or compared.

## Launcher and file contracts

[pbd-session-contract.md](docs/pbd-session-contract.md) is the full contract, with
[set-channel.md](docs/design/set-channel.md) for a running set and [launcher-menus.md](docs/design/launcher-menus.md)
for the menus in the picture. In short:

- `PBD_STOP_FILE` ends the whole run, including checkpoint loading. One reader answers it at a time
  (`core/session/pbd_stop_request.h`): the boot watch until the session takes it over.
- The direct peer route uses the `direct-v1` policy. Readiness and end files carry stable reason codes.
- The set channel exchanges bounded JSON commands and events. Set, game and command serials refuse stale requests.
- `session-health.jsonl` gets one row per second. `session-health.snapshot` holds the same row in 4096 bytes: the
  line `PBD-HEALTH-1`, a line of eight hex digits of payload length, a line of eight hex digits of FNV-1a32, then the
  JSON from byte 31, padded with spaces.
- A `pbd-replay-v2` file holds one game's initializer, confirmed inputs, sync facts and build identity. The viewer
  pauses, steps, changes speed and hands control to a player. It compares the rebuilt state with the recorded sync facts
  up to that point. A difference is logged and does not stop playback or the handover, so a replay of an older version
  still plays. A frame that cannot be lined up with the recording does stop it.
- A spectator reads confirmed inputs from local files and runs its own copy of the game
  ([spectator-wire.md](docs/design/spectator-wire.md)).
- The game window and control pipes connect to the launcher's host window ([game-hosting.md](docs/design/game-hosting.md)).
  The window outlives loading and stopping; only the stopped state releases it.
- On Windows, a fatal reporter started with `--error` runs in a kill-on-close job, so it ends with the game.

## Renderer

`rsx::thread` owns FIFO execution; each `rsx::context` owns its report labels, frame skip and caches. Checkpoints
exclude every context's report pages. FIFO positions bind PBD frame tokens to commands, and
`RSXDisplayEngine.cpp` carries the token through flip and presentation. `emulator/display/pbd_present_pacing.h` paces
presentation.

The game's load monitor reads GPU time from battle clock 2, so GPU work inside one frame takes zero time on both PCs
and the monitor prunes the same effects, which consume the same random numbers.

Resolution scaling maps presentation to the game's native coordinates. ZPASS counts are scaled by the squared render
ratio; mixed-resolution matches are untested.

## Other documents

- [SECURITY.md](SECURITY.md): which inputs are trusted, what is checked, and where to report a problem.
- [diagnostic-records.md](docs/diagnostic-records.md): the per-game summary, the peer event log, corrections, timing
  spans, health rows and freeze reports.
- [compatibility-identifiers.md](docs/compatibility-identifiers.md): stored, wire and cache spellings kept for old files.
- [custom-costume-records.md](docs/custom-costume-records.md): custom looks in sets, replays and the costume editor.
- [pbd-build-family.md](docs/pbd-build-family.md) and [pbd-hle-order.md](docs/pbd-hle-order.md): build identity and
  the checkpoint HLE table.
- [docs/design](docs/design): one note per mechanism, such as phase delay, restore clock and round capsules.
