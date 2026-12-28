# Compatibility identifiers

This page lists names and magics that other files or programs compare byte for byte: saved files, compiled objects, the other player's emulator and
the launcher. A new spelling in the source does not change a file that is already on a disk. So these stay as they are, also the ones with an older
project name in them. New names use `pbd` or `PBD`.

Paths that start with `core/` or `emulator/` are under `rpcs3/Emu/PBD/`. The launcher, its set-up scripts and the test scripts belong to other
repositories.

## Input files

| Header | Read by | Written by |
|---|---|---|
| `DR2026-PAD-TAPE 1` | `core/input/pbd_input_script.h` | Ready files of the launcher's package, and test scripts |
| `DR2026-LIVE-CMD 1` | `core/input/pbd_input_command_parser.h`, used by `emulator/input/pbd_input_live.h` | The set-up scripts |
| `DR2026_UPDATE_TAPE 1` | `core/rollback/pbd_update_script.cpp` | The launcher for a set, Practice and spectating, and test scripts |
| `pbd-tape-1` | `core/input/pbd_input_script_format.h` | Test scripts only |
| `DR2026_SESSION_REPLAY 1` | The same reader: an older name of `pbd-tape-1` | Older test scripts only |

Each is a text file that begins with its header line. `#` starts a comment.

| File | Rows | Limits |
|---|---|---|
| Pad script | Eight decimals: `port poll digital1 digital2 RX RY LX LY` | 64 KiB, 4,096 rows |
| Live command | One field per line, its name and then its values. The last line is `end` | See `pbd_input_command_parser.h` |
| Update script | `count N`, then `index p1 p2` | 64 KiB, `N` from 8 to 1,048,576, masks of 16 bits |
| Session input script | `seg segment index p1 p2` and `sync segment counter` | 64 MiB, masks of 16 bits |

- In a pad script each port starts at poll 0, increases strictly and ends neutral. The second line may be `anchor fight`; then only one port may
  have rows.
- In an update script the indices start at 0 and increase strictly. The last row leaves both ports neutral.
- In a session input script a comment takes a whole line, and comments may come before the header. `sync` names the frame counter at which a segment
  was synchronised.

## Peer packets

| Magic | Packet | Versions read |
|---|---|---|
| `PBD-PEER` | Inputs, hashes and times | 14 and 15 |
| `PBD-END!` | End of the session | 1 |
| `PBD-AUTH` | The signed form around either one | 1 |

The first two are in `core/peer/pbd_peer_message.h`, the third in `core/peer/pbd_peer_auth.h`. No other spelling is accepted.
[Network recovery](design/native-network-recovery.md#packets) has their fields.

## Replay schemas

`core/replay/pbd_replay_carry_codec.cpp` writes and reads these fields of a recorded start:

| Field | Schema |
|---|---|
| `vsMatchHistory` | `dr-vs-match-history-draft-1` |
| `actorReactionCursor` | `dr-actor-reaction-cursor-draft-1` |
| `actorMotionStep` | `dr-actor-motion-step-draft-1` |
| `actorPlanarTerms` | `dr-actor-planar-terms-draft-1` |
| `actorTransformSum` | `dr-actor-transform-sum-draft-1` |
| `actorDescriptorCode` | `dr-actor-descriptor-code-draft-1` |
| `actorDescriptorDeltas` | `dr-actor-descriptor-deltas-draft-1` |
| `descriptorDerivedFlag` | `dr-descriptor-derived-flag-draft-1` |

The recorder and the readers of whole games use these:

| Schema | Meaning |
|---|---|
| `pbd-replay-v2` | One recorded game, read by `core/replay/pbd_replay_game_file.cpp` |
| `pbd-game-start-capsule-draft-2`, `-draft-3`, `-draft-4` | The start of a game |
| `pbd-round-start-capsule-draft-1`, `-draft-2` | The start of a later round |
| `dr-native-keyread-clock-draft-1` | `carryOver.nativeInputContext`: the clock of the key reads, never copied into the game |

[Game starts](design/game-start-capsule.md) and [rounds](design/replay-round-capsules.md) list their fields. "draft" in a stored name says nothing
about its use: these files play. [Custom costumes](custom-costume-compatibility.md) has the rules for recorded looks.

## Memory and mismatch files

| Magic | Contents | Written by | Read by |
|---|---|---|---|
| `DRMD001` and a NUL | A snapshot of guest memory | `core/game/pbd_memory_dump.h` | `emulator/game/pbd_memory_dump_native.h`, `pbd_anchor_dump.cpp` |
| `PBDCC001` | What each costume may wear | `core/customs/pbd_catalogue_builder.h` | `core/customs/pbd_custom_catalogue_format.h` |
| `DRTWS001` | The pages of a checkpoint, when they are not the fixed ones of a set | A ready file of the launcher's package for Practice, and test scripts | `emulator/rollback/pbd_checkpoint_setup.cpp` |
| `DRTPB001` | The copied pages and the registers of the owner thread | `emulator/rollback/pbd_diagnostic_session.cpp` | Test scripts only |
| `DRMM0002` | The last ticks before a mismatch | `core/session/pbd_mismatch_bundle.h` | The launcher's problem reports |
| `DRMM0001` | The same without the observation. Older emulators wrote it | Nothing here | The launcher's problem reports |

Numbers are little-endian, except in the costume file.

| Magic | After the magic |
|---|---|
| `DRMD001` | u32 page count, then for each page its u32 address and 4,096 bytes |
| `PBDCC001` | Big-endian u32 row count (`row_count`, 86), then 67 bytes per row: eight big-endian u64 item masks and three colour counts |
| `DRTWS001` | u32 count from 1 to 4,096, then the page addresses in ascending order, each a multiple of 4,096. Nothing may follow |
| `DRTPB001` | u32 tick, u32 page count, the page addresses, the pages, then the registers |
| `DRMM0002` | u32 failing tick, then up to 17 ticks: u32 tick, three memory regions and the 432 bytes of `transition` |

`core/session/pbd_mismatch_transition.h` asserts the 432 bytes. [Session input records](design/session-input-records.md) names the regions and the
fields.

A checkpoint also depends on `core/rollback/pbd_checkpoint_compatibility.h` and on `core/game/pbd_hle_pinned_order.inc`. The second fixes the
numbers of the emulator's own system functions. [pbd-hle-order.md](pbd-hle-order.md) says why.

## Compiled objects

| Name | Where | Meaning |
|---|---|---|
| `v9-dr2026-abi7-` | `cache_key_prefix` in `emulator/game/pbd_ppu_object_name.h` | Start of the name of every compiled PPU object |
| `__dr2026_update_latch` | `update_latch` there | The object's call at a frame boundary |
| `__dr2026_fn_probe` | `function_probe` there | The object's call at a probed function |
| `__dr2026_get_tb` | `read_timebase` there | The object's read of the time base |

`rpcs3/Emu/Cell/PPUTranslator.cpp` emits the three calls and `PPUThread.cpp` links them. A cached object keeps them as text. A new prefix throws away
the compiled game of every player; it is needed when the emitted code changes and no other part of the name does.
[Compiled object names](design/ppu-object-names.md) describes the rest of a name.

## First set-up

`emulator/input/pbd_input_live.cpp` and `pbd_first_run_report.cpp` write these for the launcher's set-up scripts:

| Value | File |
|---|---|
| `dr2026-input-live-obs-v1` | Each observation while a set-up script plays |
| `dr2026-first-run-verification-v1`, `-v2` | The result of the check after set-up |
| `dr2026-first-run-native` | The `emitter` of that result |

The launcher keeps `dr2026-first-run-identity-lite-v1` in its set-up record, `dr2026-practice-checkpoint-v1` in the record of the Practice checkpoint,
and the switches of a run under `dr2026_environment` in `run.json`. It reads switches with the older prefix `DR2026_` there as `PBD_`.

## Debugger stub

`rpcs3/Emu/GDB.cpp` adds `DR2026SafeDetach+` to its answer to `qSupported`. The feature means: a detach (`D`) or a lost connection removes the
breakpoints this stub set and lets the emulator run again if it ran before. RPCS3 does not send it, so a client that needs this can ask for it.
