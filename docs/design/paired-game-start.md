# Paired game starts

A watcher can join a set that is already past its first game. Its copy of the game then starts from a
[start capsule](game-start-capsule.md) instead of a fresh boot. Both fighters' games write a capsule for the same game. A
paired start carries both, so that one player's file alone cannot decide what the watcher sees.

Source: `rpcs3/Emu/PBD/core/match/pbd_paired_game_start.cpp`. The pair travels in the watcher's
[session file](spectator-wire.md#session-file) as `capsuleStart.pairedStart`.

## Fields

| Field | Value |
|---|---|
| `schema` | `pbd-paired-game-start-1` |
| `source` | `left` selects the left player's capsule |
| `captures.left`, `captures.right` | One capture for each player |
| `proof` | The facts of the first frame after the start |

A capture has exactly these fields:

| Field | Value | Limit |
|---|---|---|
| `generation` | The generation of the game that wrote it, as decimal text | 1 to 20 digits, no leading zero |
| `envelope` | Envelope text | 65,536 bytes, 16,384 JSON values |
| `envelopeIdentity` | The envelope's SHA-256 as the launcher checked it | 64 lower-case hex digits |
| `buildFamily` | The build family of the emulator that wrote it, in both captures or in neither | 64 lower-case hex digits |

Named build families must match. Within a family the emulator files can differ.
Without a family both captures must name the same emulator hash.

The envelope uses schema `pbd-game-start-capsule-envelope-1` and has exactly `schema`, `game`, `sourceBoundary`, `build` and
`capsule`. `build` has exactly `capsuleSchema`, `emulatorSha256` and `gameExecutableSha256`.

The proof has exactly these fields:

| Field | Value |
|---|---|
| `encoding` | `pbd-sync-facts-v1` |
| `definition` | `pbd-peer-sync-v3` |
| `firstFrame` | The number of the first input frame, equal to `capsuleStart.firstFrame` |
| `factsHex` | The 48 bytes of that frame's [sync record](spectator-wire.md#sync-record), in lower-case hex |

The record must name the boundary after `sourceBoundary`, the segment in `inputSegment`, all three hashes (mask 7), a scene of at
most 32 and a gate hold of 0 or 1.

## Envelope comparison

The two envelopes must be equal in every field, array element and actor byte. The list of exceptions is part of the code. A
capture cannot add to it.

| Value | Comparison | What the watcher uses |
|---|---|---|
| `generatorContext.mt.index` and `mt.words` | Check the index and state shape on each side | Its own values |
| The same two fields in `carryOver.styleProducer.generatorContext` | The same | Its own values |
| `carryOver.nativeInputContext.counter` | Check each unsigned counter | Its own counter |
| The bone-root pointer in each actor record | It points at an object of one boot | Its own pointer |
| `quiet` and `words` of each person in `carryOver.backgroundCharacters` | Check unsigned values | The left player's |
| `placements`, even if present on only one side | Validate and omit from comparison | Neither |
| `build.emulatorSha256`, when the captures name one build family | Each envelope keeps the hash of its own file | Neither |

The excepted values are still checked: an index is at most 624, there are 624 words of 32 bits, and a counter and each value of a background
person are 32-bit numbers. `placements` has the form a [start capsule](game-start-capsule.md) gives it. The number of background people, their order and each `kind` must be equal. The actor records are 4,512 bytes; all
but the two pointers of 4 bytes must be equal.

The left capsule must also equal `capsuleStart.capsule`, without exceptions. Both capsules must hold every carried field, because a
fresh boot cannot rebuild a value that the last game left behind.

## Checks

| Step | Check | Refusal |
|---|---|---|
| Session file | Schema `pbd-spectator-session-2` and a paired start come together, never one without the other | `spectator_paired_start_required` |
| Launch | `PBD_SPECTATOR_NATIVE_3=1`, besides `PBD_SPECTATOR_NATIVE_2=1` for any capsule start | `spectator_paired_start_unavailable` |
| Pair | Two captures that name a build family name the same one | `spectator_paired_start_build_family` |
| Pair | The rules above, and the left capture comes from the emulator named in `recordingEmulatorSha256` | `spectator_paired_start_invalid` |
| First input packet | Its first sync record equals the proof, byte for byte | `capsule_proof_mismatch` |
| First frame | Coordinates must agree. Normal playback compares shared hash regions and logs differences. Exact mode requires matching masks and hashes | `peer_sync_hash_mismatch` for a hash difference in exact mode |

`emulatorSha256` in the session file is the watcher's own emulator. `recordingEmulatorSha256` is the left player's emulator. The two may
differ. The game executable and the capsule schema must be the same in both captures.

The launcher's `src/spectator/spectatorPairedStart.ts` checks the two envelopes. The native reader checks
the form of each `envelopeIdentity`.

## Tests

`rpcs3/tests/pbd/spectator_start_test.cpp` builds paired session files in code.

- `OriginalPairedGameStartsRequireTheirOwnSessionVersion` accepts two made-up pairs. It refuses them under the older schema, without the
  launch switch and with a generator difference that is not on the list.
- `PairedFirstFrameMustExecuteItsOriginalFullProof` rejects a substituted first packet. A simulated hash
  difference is reported in normal mode and refused in exact mode.

They check the reader. Whether a joined game plays on correctly needs a watched match between two PCs.
