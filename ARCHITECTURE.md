# Architecture

PBD is RPCS3 with rollback netplay, lobby sets, replays, spectating and Practice for one game (NPUB30009). The
launcher in the product repository chooses the mode, settings, peer and controls; this process runs the game, the
rollback and the session. [SOURCE.md](SOURCE.md) lists every file the fork adds or changes against upstream.

## Layout

The fork's code is under `rpcs3/Emu/PBD/`. Paths below that start with `core/`, `emulator/` or `platform/` are in it.

- `core/` holds rules, codecs and game policies. It includes no emulator header except `util/types.hpp`, the bundled
  SHA-256 and zstd. Many files still use the game's guest addresses and byte order through a memory callback.
- `emulator/` connects those rules to RPCS3: guest memory, PPU and SPU state, RSX and the system object. The session,
  input placement and corrections live here.
- `platform/` holds the native implementations: environment, files, sockets, key delivery, input, window, clips and
  audio. Each service reports whether it exists through `pbd::platform::query`.

`core/` and `emulator/` share these areas:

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
| `util` | JSON, environment switches, host information |

Code that extends one upstream subsystem stays beside it: pad handlers in `rpcs3/Input`, the pad module's session
input in `rpcs3/Emu/Cell/Modules`, overlays in `rpcs3/Emu/RSX/Overlays/pbd` and the game window in `rpcs3/rpcs3qt`.

Core calls five functions it does not define: `pbd::fight_tape_enabled`, `observe_fight_tape` and `fight_tape_at`
(`rpcs3/Emu/Cell/Modules/pbd_pad_read.cpp`), `pbd::owner_timeline::thread_cycles` (`platform/pbd_owner_timeline.cpp`)
and `pbd::replay_pacing::notify_vblank` (`rpcs3/Emu/RSX/RSXThread.cpp`). The [core target](docs/core-target.md)
builds every core header and links them against an example host.

## Entry points

The same list is in the [README](README.md#entry-points).

| Area | Start here |
|---|---|
| Frame boundary and rollback | `emulator/rollback/pbd_rollback_session.cpp`, `pbd_boundary_dispatch.cpp`, `pbd_correction_execution.cpp` |
| Peer link | `emulator/peer/pbd_peer_configuration.h`, `pbd_peer_poll.h`, `pbd_peer_receiver.h`; wire codec `core/peer/pbd_peer_message.h` |
| Game callbacks | `emulator/game/pbd_fn_hook.cpp`; game identifiers in `core/game/pbd_supported_game.h` |
| Lobby sets | `core/match/pbd_set_channel.h`, `pbd_lobby_set_driver.h`; `emulator/match/pbd_direct_match.cpp` |
| Replays | `emulator/replay/pbd_live_replay.cpp`; `core/replay/pbd_match_recording.h`, `pbd_replay_game_file.h` |
| Spectating | `core/match/pbd_spectator_local_channel.h`; `emulator/match/pbd_spectator_boundary_steps.h`, `pbd_spectator_session.cpp` |
| Practice | `emulator/practice/pbd_practice_native.cpp`; the models in `core/practice` |
| Input | `core/input`; `rpcs3/Input/pbd_pad_*`, `rpcs3/Emu/Cell/Modules/pbd_pad_*` |
| Display and window | `core/display`; `rpcs3/Emu/RSX/Overlays/pbd/`, `rpcs3/rpcs3qt/pbd_game_window*` |

## One frame boundary

The game's main PPU thread is the owner thread. All guest-memory work happens on it.

1. `PPUThread.cpp` calls `pbd::rollback_session::observe()` when the main thread reaches one of the checked
   per-frame addresses. Several addresses mark stages of one frame.
2. `session_runtime::boundary::run()` (`pbd_rollback_session_run.cpp`) handles standby, set starts, peer traffic, replay
   and Practice controls, then dispatches the tick (`pbd_boundary_dispatch.cpp`).
3. At the frame's first address the tick captures a checkpoint of guest memory and CPU and SPU state into the ring.
4. If a received remote input differs from its prediction, the correction restores the checkpoint of the first wrong
   frame and re-executes up to the present with the corrected input.
5. At the later addresses the tick places the delayed local input and the best remote input, received or predicted,
   into the game's pad words.
6. The completed row goes to the record writer thread, the replay recorder and the spectator channel. Its state hash
   goes to the peer, which compares it with its own.

Checkpoint restore order and the excluded writes are part of correctness. Each checkpoint writer owns its exclusion
mask, ranges and write plan; `core/rollback/pbd_checkpoint_write_plan.h` selects the bytes and
`core/rollback/pbd_undo_restore.h` selects the retained preimages. [rollback-memory.md](docs/design/rollback-memory.md)
lists the exclusions.

## Threads

- The receive thread queues authenticated datagrams; the owner thread consumes them.
- The record writer reads published rows and end facts and owns the diagnostic files. It cannot write guest memory.
- Presentation, controller polling and window requests run on their own threads and change simulation state only
  through the owner's boundary.
- Controller polling enumerates and reads devices outside the guest pad mutex; only applying a completed report
  holds it.

The freeze probe runs once, after four seconds without a boundary outside pause. It asks the PPU and RSX owners for
their saved fields through pending work, waits at most 10 ms for each, and reads guest memory without blocking.

## State owners

`pbd::rollback_session` keeps the public entry points and owns one object per mode, all in `pbd::session_runtime` and
made together by `configure()`:

| Owner | Holds | Header | Code |
|---|---|---|---|
| `rollback_engine` | Configuration (`configuration::boot()`), launch, input sequence, history, checkpoints, re-execution, correction, undo and fault capture, battle clock, host timing, the session's shared index space (segments, gate, digests), records and trace, match summary, throw break, the in-game menu channel, direct match, pacing channel, end reason | `emulator/rollback/pbd_rollback_engine.h` | Tick dispatch, checkpoint capture and restore, correction, publication and completion, input rings, stop file |
| `peer_match` | Peer link, timing, delay and prediction, recovery; the lobby set and match standby | `emulator/peer/pbd_peer_match.h` | Readiness, sending, polling, receiving, timing, configuration, lobby commands, profiles, match standby |
| `replay_playback` | Match recording, replay controls and viewer, takeover, rewind | `emulator/replay/pbd_replay_playback.h` | Replay controls and pad steps, takeover restore, rewind |
| `practice_state` | Dummy, recordings, movement, menus | `emulator/practice/pbd_practice_state.h` | Practice steps |
| `spectator_state` | A watcher's channel, pace and saved presentation | `emulator/match/pbd_spectator_state.h` | Spectator standby and boundary steps |
| `diagnostic_state` (diagnostic flavour) | Experiments and probes, inside the engine | `emulator/rollback/pbd_diagnostic_session.h` | The diagnostic hooks |

A `session_runtime::boundary` (`emulator/rollback/pbd_boundary.h`) is one boundary call: the engine, the owners, the
owner PPU and the stage pc. Steps that need a whole boundary derive from it and add their own locals; steps that need
less (profiles, peer configuration, undo capture, the record writer, the receiver) take only the owners they use. A
step ends the run with `session_runtime::finish()`, which records the end in the engine and the peer match.

The session releases the owners in reverse: Practice (its store reset first), replay, the watcher, the peer match and
its receiver, then the engine and its record writer.

## Configuration

`pbd::configuration::environment` (`core/session/pbd_environment_snapshot.h`) is the only reader of the process
environment. It captures an immutable snapshot at process start, at every boot and after each `pbd::env::set_*`;
readers take `current()`. `pbd::session_mode` derives the launch kind from it: peer, lobby set, spectator, replay,
Practice, offline play and Customize. [environment-controls.md](docs/environment-controls.md) lists every switch.

## Flavours

The player flavour is the default. The diagnostic flavour adds `PBD_DIAGNOSTIC_BUILD` (CMake option
`PBD_DIAGNOSTIC_BUILD=ON`, MSBuild `/p:PbdDiagnosticBuild=true`). It compiles the diagnostic session, the test
switches in `core/session/pbd_diagnostic_harness.h` and the probes that inject faults. In the player flavour each
diagnostic hook is an inline constant, so call sites carry no `#ifdef`. A replay refuses to start while a switch
listed in `core/replay/pbd_replay_switches.h` is set.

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

Both peers compare confirmed-frame hashes. A mismatch ends the session; a missing hash stays unchecked.

The fork writes the same maximum customization balance to each supported copy of the customization record at the
first selection screen, before the first digest, and sets the session stage list for both players. The setup digest excludes the balance,
and no message, replay or set record carries it.

## Launcher and file contracts

[pbd-session-contract.md](docs/pbd-session-contract.md) is the full contract. In short:

- `PBD_STOP_FILE` ends the whole run, including checkpoint loading. One reader answers it at a time
  (`core/session/pbd_stop_request.h`): the boot watch until the session takes it over.
- The direct peer route uses the `direct-v1` policy. Readiness and end files carry stable reason codes.
- The set channel exchanges bounded JSON commands and events. Set, game and command serials refuse stale requests.
- `session-health.jsonl` gets one row per second. `session-health.snapshot` holds the same row in 4096 bytes: the
  line `PBD-HEALTH-1`, a line of eight hex digits of payload length, a line of eight hex digits of FNV-1a32, then the
  JSON from byte 31, padded with spaces.
- A `pbd-replay-v2` file holds one game's initializer, confirmed inputs, sync facts and build identity. The viewer
  pauses, steps, changes speed and hands control to a player after the rebuilt state passes the recorded sync check.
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

- [pbd-session-contract.md](docs/pbd-session-contract.md): launcher files, reason codes and the per-game summary.
- [diagnostic-records.md](docs/diagnostic-records.md): trace queues, peer event log, timing spans and health rows.
- [compatibility-identifiers.md](docs/compatibility-identifiers.md): stored, wire and cache spellings kept for old files.
- [custom-costume-records.md](docs/custom-costume-records.md): custom looks in sets, replays and the costume editor.
- [pbd-build-family.md](docs/pbd-build-family.md) and [pbd-hle-order.md](docs/pbd-hle-order.md): build identity and
  the checkpoint HLE table.
- [docs/design](docs/design): one note per mechanism, such as phase delay, restore clock and round capsules.
