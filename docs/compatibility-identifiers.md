# Compatibility identifiers

Stored headers, wire magics, JIT symbols and schema strings are contracts. Source names use PBD; the spellings
below remain accepted or emitted where stated. Retain their bytes: changing a label in source does not migrate
saved inputs, checkpoints, cached objects or a connected peer. No removal version is specified.

The older spellings below identify stored and wire formats. Saved files, cached compiled objects,
connected peers and readers outside this executable compare their exact bytes. New identifiers use
`pbd` or `PBD`. The `DRMD001`,
`DRTWS001`, `DRMM0001`, `DRMM0002` and `DRTPB001` magics under [Memory and checkpoint records](#memory-and-checkpoint-records)
are retained the same way: they are format tags of this project's own diagnostic files (guest-memory snapshots,
page lists, mismatch rows and tick pages), and existing files and their readers check them byte for byte.

Paths beginning `core/` or `emulator/` are under `rpcs3/Emu/PBD/`. Companion paths identify the launcher/setup
consumer, rather than a file in this checkout.

## Input and peer contracts

| Identifier | Owner and reader | Current producer | Retention |
|---|---|---|---|
| `DR2026-PAD-TAPE 1` | Pad-script reader `core/input/pbd_input_script.h`, used by the Cell pad adapter | None in the emulator or launcher; external scripts write the text format below | Required input header; retain. |
| `DR2026-LIVE-CMD 1` | `core/input/pbd_input_command_parser.h`; `rpcs3/Emu/Cell/Modules/pbd_input_live.h` | None in the emulator or launcher; external scripts write the text format below | Required command header; retain. |
| `DR2026_UPDATE_TAPE 1` | `core/rollback/pbd_update_script.h` | Companion watcher profile; external scripts also write it | Required update-script header; retain. |
| `pbd-tape-1`, `DR2026_SESSION_REPLAY 1` | `core/input/pbd_input_script_format.h` and the session replay reader | None in the emulator or launcher; external scripts write either header | Both identify the same session input format; retain both accepted headers. |
| `PBD-PEER`, `PBD-END!` | `core/peer/pbd_peer_message.h` | Its input/end encoders | Current datagram magics; input versions 12 and 13 have different tails. |
| `DR26PEER`, `DR26END!` | Same decoder accepts these aliases | Current encoders emit the PBD magics | Retain reader acceptance; the alias alone does not bypass version, extent or authentication checks. |

Each text script begins with its header line, and `#` starts a comment. A session input script may put comment
lines before its header and accepts `#` only at the start of a line.

- A pad script may follow the header with `anchor fight`, then has rows of eight unsigned decimals,
  `port poll digital1 digital2 RX RY LX LY`. Each port starts at poll 0, increases strictly and ends neutral; a
  script holds at most 64 KiB and 4,096 rows.
- A live command has one line per field, its name then its values (`run`, `seq`, `op`, `buttons`, the `*_polls`
  counts, `ack_mode`, `ack` and `dump`), and ends with `end`.
- An update script has `count N` (8 to 1,048,576), then `index p1 p2` rows: indices start at 0 and increase
  strictly, the masks are 16-bit, and the last row leaves both ports neutral.
- A session input script has `seg segment index p1 p2` input rows and `sync segment counter` rows, the frame
  counter a segment was synced at.

## Replay schemas

`core/replay/pbd_replay_carry_codec.h` writes and reads these eight schema/field pairs. They are current emitted
names, not obsolete aliases:

| Field | Exact schema |
|---|---|
| `vsMatchHistory` | `dr-vs-match-history-draft-1` |
| `actorReactionCursor` | `dr-actor-reaction-cursor-draft-1` |
| `actorMotionStep` | `dr-actor-motion-step-draft-1` |
| `actorPlanarTerms` | `dr-actor-planar-terms-draft-1` |
| `actorTransformSum` | `dr-actor-transform-sum-draft-1` |
| `actorDescriptorCode` | `dr-actor-descriptor-code-draft-1` |
| `actorDescriptorDeltas` | `dr-actor-descriptor-deltas-draft-1` |
| `descriptorDerivedFlag` | `dr-descriptor-derived-flag-draft-1` |

`emulator/replay/pbd_live_replay.cpp` writes `carryOver.nativeInputContext.schema` as
`dr-native-keyread-clock-draft-1`; `emulator/replay/pbd_replay_capsule_start.h` reads it. The value records the
key-read clock; playback never copies it into a fresh game's running input clock.

The same recorder emits `pbd-game-start-capsule-draft-2`, `-draft-3` or `-draft-4`, and
`pbd-round-start-capsule-draft-1` or `-draft-2`. `core/replay/pbd_replay_game_file.h` reads the completed
`pbd-replay-v2` format; the native start and round readers apply their additional checks. Retain these names
and the markers that must be present and false. “draft” in a stored name does not disable playback.
[Game starts](design/game-start-capsule.md), [rounds](design/replay-round-capsules.md) and
[custom costumes](custom-costume-compatibility.md) specify admission and execution limits.

## Memory and checkpoint records

The code defines the following meanings. Retain the magics exactly; they are format identifiers, not renamable
display text.

| Magic | Owner/reader | Current producer and layout |
|---|---|---|
| `DRMD001` plus NUL | `core/game/pbd_memory_dump.h`; native snapshot reader/paste in `emulator/game/pbd_memory_dump_native.h` and `pbd_anchor_dump.cpp` | Native guest-memory snapshot writer: 8-byte magic, little-endian u32 page count, then u32 guest address and 4,096 bytes per page. |
| `PBDCC001` | `core/customs/pbd_custom_catalogue_format.h` | Setup writes an 8-byte magic, a big-endian u32 row count and one entry per costume row. Each entry holds eight big-endian u64 item words and three colour-count bytes. |
| `DRTWS001` | `emulator/rollback/pbd_checkpoint_setup.cpp` | No producer in this executable: explicit capture consumes an external page-list file. Magic, u32 count (1–4,096), then sorted unique 4 KiB-aligned u32 addresses, exact file extent. |
| `DRMM0002` | Companion `launcher/src/diagnostics/problemReportMismatch.ts` | [Transition records](design/session-input-records.md) append a 384-byte observation to each retained tick. |
| `DRMM0001` | Companion `launcher/src/diagnostics/problemReportMismatch.ts` | `emulator/rollback/pbd_rollback_session_rows.cpp`: failing tick followed by retained tick index and three combat regions per record; at most the failing tick and preceding sixteen. |
| `DRTPB001` | No reader in the emulator or launcher; external analysis reads the files | `emulator/rollback/pbd_tick_entry.cpp` and `pbd_diagnostic_session.cpp`: tick index, page count, page addresses, captured pages and owner context. |

Checkpoint compatibility additionally depends on `core/rollback/pbd_checkpoint_compatibility.h` and
`core/game/pbd_hle_pinned_order.inc`. The latter fixes firmware HLE slots; it is emulator compatibility data, not game state.

## Compiled objects and local observation

`pbd::ppu_import::cache_key_prefix` in `emulator/game/pbd_ppu_object_name.h` holds the `v9-dr2026-abi7-` prefix;
`pbd_ppu_object_name.cpp` follows it with the PPU layout, policy/probe tags and object identity. `rpcs3/Emu/Cell/PPUThread.cpp` consumes those names in the object cache.
Retain the prefix and its ABI meaning; incompatible emitted code requires a matching code-identity change,
not a cosmetic spelling substitution. [Compiled object names](design/ppu-object-names.md) describes the tags.

The other `pbd::ppu_import` entries hold the link symbols `rpcs3/Emu/Cell/PPUTranslator.cpp` emits and `PPUThread.cpp`
registers: `__dr2026_update_latch`, `__dr2026_fn_probe`, `__dr2026_get_tb`, `__dr2026_undo`,
`__dr2026_undo_on_ptr` and `__dr2026_undo_bits_ptr`. The compiled-object validator also inspects
`__dr2026_fn_probe`. Retain these JIT link spellings with their cache compatibility.

The Cell pad adapters write `dr2026-input-live-obs-v1`, `dr2026-first-run-verification-v1` and
`dr2026-first-run-verification-v2`, with emitter `dr2026-first-run-native`. Companion setup readers consume
these first-run observations. Retain their schema and emitter values; changing a source identifier does not
change the host's parser. The same principle applies to existing diagnostic column names and log channels.

## Companion records

Launcher setup reads `dr2026-first-run-live-recipe-v1` in recipes, `dr2026-first-run-identity-lite-v1` in setup
records and `dr2026-practice-checkpoint-v1` in Practice checkpoints. The interval coverage reader checks
the eight-byte header `DR26INT1`.

In run.json the field `dr2026_environment` holds recorded switches. Its older keys and warmup fingerprints
use the prefix `DR2026_`. Report readers recognize that prefix when filtering names and paths.
The replay log reader also accepts the older channel `DR2026_REPLAY`. Earlier compiled objects have the
prefix `v8-dr2026-abi7-`. The Windows installer upgrade identifier derives from `com.dr2026.launcher`.

## Debugger stub

`rpcs3/Emu/GDB.cpp` adds the feature `DR2026SafeDetach+` to the stub's `qSupported` reply (`pbd_supported_features`). It tells a client that
a detach (`D`) or a dropped connection removes the breakpoints this stub set and restores the emulator's previous
running state. Stock RPCS3 does not send it, so a client that needs that cleanup can require it. Retain the
feature name: it is part of the debugger protocol, not a source name.
