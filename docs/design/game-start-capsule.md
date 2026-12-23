# Game-start capsule

A replay file and a late watcher use the same capsule for the current game. The recorder captures it on the owning PPU thread immediately before the native match initializer, before that initializer overwrites retained actor values. Capsule playback starts a fresh game and applies named values through the game's initializer. That path requires neither earlier games nor savestates.

## Versions and validation

The recorder uses anchor `before-native-match-initializer` and marks capsules `qualified: false`. It emits
`pbd-game-start-capsule-draft-2` for stock input timing, `pbd-game-start-capsule-draft-3` when the throw-break
rule is carried, and `pbd-game-start-capsule-draft-4` for custom looks. Native readers recognize all three;
watcher capability and switch checks are separate transport requirements. Each frame of recorded playback still
has to pass its recorded sync check.

The native capsule-start text entry accepts 1 byte through 256 KiB of UTF-8 JSON, at most 16,384
nodes and 65,536 bytes per string (`emulator/replay/pbd_replay_capsule_start.h`). The JSON parser rejects
malformed input, duplicate keys and invalid UTF-8. It does not reject every unknown member. The native
serializer preserves object insertion order; canonical envelope ordering and hashing belong to the launcher.
Unsigned integer containers preserve signed and float bits without floating-point conversion.

The tables describe recorder output.
The native start reader requires the supported schema and anchor, initializer 2, a nonzero seed equal to the
session seed, selection, host counters, carry rules and both generator contexts. It checks present players
as a two-element array, optional rank 0-36 and custom looks; it does not validate player id/name/fighter/costume
as simulation identity. Missing or invalid optional wins/losses display pairs read as zero. `allowJinpachi`
defaults true when absent. `nativeInputContext` is optional, but its schema and counter are checked when present.
`qualified`, `nativeResourceState`, host `sourceSegment`, `styleProducerBoundary` and generator observation
markers are recorder metadata rather than gates in this entry. The completed-file reader separately requires
those markers to be false, as described below.

Each of the 18 names in `core/replay/pbd_replay_carry_codec.h` `carried_fields` decodes as optional; a present
field must be whole and valid. Game 1 can begin with absent fields left at fresh-boot values. Playback admission
requires all 18 for game 2 and later. It refuses absent later-game state rather than approximating it.

## Capsule fields

| Field | Exact value or shape |
|---|---|
| `schema`, `anchor`, `qualified` | Constants above, `false` for this draft |
| `initializer` | Native kind `2` or `8`; current fresh-file engine supports `2` and refuses `8` |
| `sessionSeed` | Nonzero u32 |
| `players` | Left, right array of `{id, name, fighter, costume, row, rank}`; recorder id/name 1–128 UTF-8 bytes; fighter/costume u16; row 0–84; rank 0–36. Optional `wins`, `losses`, and custom `look: {slot, bytes}`. |
| `selection` | `{leftRow, rightRow, allowJinpachi, stage, roundsToWin, roundTimeIndex}`; rows equal their player rows; boolean rule; stage 0–39; rounds 1–5; time index 0–4 |
| `hostContext` | `{matchReseedsBefore, mobBatchesBefore, sourceSegment, segmentCounter}`, each u32 |
| `generatorContext` | Generator inventory below |
| `carryOver` | `vsMatchHistory` and the rule fields below; each carried retained field below when its recorder wrote it |
| `nativeResourceState` | `null`; no raw address, executable, cache path or snapshot |

The fresh-file initializer admits stages 0x00–0x0d, 0x0f, 0x11–0x22 and 0x25 only (`core/match/pbd_stage_rule.h`). Host `matchReseedsBefore` is limited to 125 and `mobBatchesBefore` to 4096; both native ordinals are at most 32. Recorded rounds/time must agree with the carried rule bytes. Player labels are display data and never identify resource banks or influence the simulation.

`matchReseedsBefore` and `mobBatchesBefore` are the host's reseed counters at the anchor. Playback starts its match numbering from `matchReseedsBefore` before it loads the stage. It starts with no mob batches, because `mobBatchesBefore` already counts the mob batches of this game's stage load, which playback runs again; at the match initializer playback refuses unless it has counted the same number.

## Generator inventory

| Field | Shape |
|---|---|
| `sharedLibc140Hex` | Exactly 280 lowercase hex characters (seed plus 136 bytes) |
| `flowLcg` | Two u32 values |
| `mt` | `{index, words, stableSample, globallyCoherent}`; index 0–624, 624 u32 words, `true`, `false` |
| `network` | `{matchSeedLcg, state, count}`, each u32 |
| `mokujin` | `{stylesHex, eligibilityHex}`, exactly 36 and 16 lowercase hex characters |
| `inventoryExhaustive` | `false` in this draft |

The MT table is sampled twice on the recorder's owner thread and the two samples must match; a match shows that the table did not change between them, not that every guest writer was idle. Generator state is applied at its documented native boundary; host reseed counts, input counters and game RNG values are separate quantities.

## Retained actor fields

Each entry has the exact schema and payload from `pbd_replay_carry_codec.h` and the launcher's `retainedGameState.ts`. `pair` means left then right; `matrix` means two terms per actor; `triple` means XYZ. Numeric widths are unsigned bit containers.

| Field | Schema | Payload |
|---|---|---|
| `vsMatchHistory` | `dr-vs-match-history-draft-1` | completedGames u32, wins u16 pair |
| `actorPlanarTerms` | `dr-actor-planar-terms-draft-1` | s32Bits u32 matrix |
| `descriptorDerivedFlag` | `dr-descriptor-derived-flag-draft-1` | value u8 |
| `actorTransformSum` | `dr-actor-transform-sum-draft-1` | f32Bits u32 pair |
| `actorDescriptorCode` | `dr-actor-descriptor-code-draft-1` | codes u16 pair |
| `actorDescriptorDeltas` | `dr-actor-descriptor-deltas-draft-1` | s16Bits u16 matrix |
| `actorReactionCursor` | `dr-actor-reaction-cursor-draft-1` | ports pair: `none`; records80/samples16 index, byteOffset, bankStyle; or bankOffset base, byteOffset, bankStyle |
| `actorMotionStep` | `dr-actor-motion-step-draft-1` | f32Bits u32 matrix |
| `actorLastReactionCode` | `pbd-actor-last-reaction-code-1` | codes u16 pair |
| `actorReactionConditions` | `pbd-actor-reaction-conditions-1` | command11e and command22 boolean-bit pairs (0 or 1) |
| `actorBoneSegments` | `pbd-actor-bone-segments-1` | ports pair of four startF32Bits/endF32Bits u32 triples |
| `actorReactionResult` | `pbd-actor-reaction-result-1` | ports pair: origin none, commandGroup/recordEntry index and bankStyle, dataPrefix byteOffset and bankStyle, or bankOffset base, byteOffset and bankStyle |
| `actorHitContacts` | `pbd-actor-hit-contacts-1` | ports pair of two contacts: endF32Bits/deltaF32Bits u32 triples, sphereIndex 0–13 |
| `actorSegmentDeltas` | `pbd-actor-segment-deltas-1` | ports pair: ownF32Bits/copiedF32Bits u32 triples |
| `actorPriorLife` | `pbd-actor-prior-life-1` | fixed16Bits u32 pair |
| `actorReactionScalar` | `pbd-actor-reaction-scalar-1` | f32Bits u32 pair |
| `actorPreviousBlendWeight` | `pbd-actor-previous-blend-weight-1` | f32Bits u32 pair |
| `previousGameFlow` | `pbd-previous-game-flow-1` | words: five u32 flow and side words the game before it left |
| `actorRecords` | `pbd-actor-records-1` | bytesHex: both fighters' records (`pbd_supported_game.h` `actor_records_bytes`) |

Resource references resolve against the loaded, relocated COM bank of the recorded style, with member and alignment bounds checked. They never carry an address from the recording PC. Result-reference origins preserve their distinction, including the relocated payload prefix.

A character change can leave an actor cursor or result pointing into the previous COM image's slot. The recorder first uses the existing member forms where they identify the retained word. Otherwise, `bankOffset` records a byte offset and style relative to the active `opposing` or `own` image, the verified fixed `stockLeft` or `stockRight` image, or the 32-byte `executable` table in the executable's data with style zero. The style-copying fighter can use an alternate active image while the same style's ordinary image stays resident in its fixed side slot. The fixed references start in the COM payload and stop at the verified image end. In a mirror match both fighters use the left slot's image and nothing fills the right slot, so `stockRight` then covers that whole slot under the style both use: it carries addresses kept from the pairing before, whose image a fresh game never loads. All COM offsets stay inside the slot span and end before an adjacent loaded image. A cursor is halfword-aligned and a result is word-aligned. Playback resolves each offset against the loaded image and style, writes and reads back the exact word, and refuses mismatches.

`actorRecords` keeps the addresses of each fighter's last moves as raw words. When the next game loads a shorter image into a slot, they can lie behind its end. Playback accepts them anywhere in the payload of the two fixed slots, provided the slot can be read, and restores them exactly, since every frame's hash covers them. The match does not depend on what they point to.

## Additional rule and producer fields in carryOver

| Field | Shape and use |
|---|---|
| `nativeOrdinal` | u32, native game-start ordinal |
| `appliedHandicapPercent` | Two u16 values, each 1–200, observed before native maximum-life calculation |
| `nativeInputContext` | `{schema: "dr-native-keyread-clock-draft-1", counter: u32}`; boundary witness, never copied into the running input clock |
| `nativeReplayFlag` | `0` for an ordinary recording |
| `styleProducer` | `{generatorContext, nativeOrdinal, nativeReplayFlag, leftRow, rightRow}` recorded before the style producer; generator shape above, u32 ordinal, flag 0, rows 0–84 |
| `styleProducerBoundary` | u32 source boundary, no later than the game-start boundary |
| `roundOptionBytesHex` | 26 lowercase hex characters |
| `roundsOptionHex` | 2 lowercase hex characters |
| `gameRuleWordsHex` | 88 lowercase hex characters |

## Completed-file admission

`core/replay/pbd_replay_game_file.h` parses exactly one game in a `pbd-replay-v2` file, with
`version: 2` and `draftRevision: 2`. The limit is 16 MiB, 100,000 expanded inputs and 32 round entries;
its node allowance is `100000 * 10 + 262144`. Build identity requires the supported game
executable SHA-256, a 64-character lowercase `emulatorSha256`, and a recognized `capsuleSchema`
matching the capsule. The recording emulator hash is provenance, not an equality gate against this build.

`games[0].number` is 1–65535 and must equal `match.number`. `match.endReason` must be `completed`;
`match.resultQualified`, `capsule.qualified` and `timeline.qualified` must each exist and be false.
Exactly one final score reaches `selection.roundsToWin` (1–5); the other is below it. `match.winner`,
`match.roundsToWin` and `match.stage` must agree with that score and selection.

`inputStream` contains ordered segments `{startTick, ticks, counter, sourceSegment, changes}`.
`startTick` equals the expanded input count so far; positive `ticks` stay within the input bound and
cannot overflow the u32 counter. `changes` has increasing offsets beginning at zero, each
`[offset, leftWord, rightWord]`, with u16 words. `timeline.ticks` and `timeline.endTick` equal the
expanded input count. `syncFacts` uses `encoding: pbd-sync-facts-v1`, `definition: pbd-peer-sync-v3`
and 64 URL-safe base64 characters per 48-byte frame. Segments must match the input and boundaries
must be consecutive. Scenes are 8, 16 or 17; mask is 0–7 (exactly 7 in battle); gate hold is 0 or 1.

Parsing alone can return a file without sync facts. `playback_refusal` then requires one fact for
every input and all 18 carried fields for a later game, returning `replay_sync_facts_required` or
`replay_previous_game_carry_required`. `emulator/replay/pbd_direct_replay_configuration.cpp` applies
both stages in an ordinary build: playback is implemented, with no diagnostic-build requirement.
It also requires an isolated session, supported loaded executable, nonzero matching seed, an absolute
`.pbdreplay` path, stable size/modification time during the read, optional expected file hash, and
successful capsule initialization. Round availability has additional [requirements](replay-round-capsules.md).

## Storage and spectator transport

The recorder bounds each journal row, including its newline, to 65,536 bytes and each game journal to 64 MiB. It opens one `game-N.partial.jsonl` at game start, writes the capsule first, appends round capsules and inputs with their 48-byte `pbd-sync-facts-v1` records, and closes at the native game-end boundary. The launcher finalizer creates one immutable `pbd-replay-v2` file for that game and retains the recording emulator and game-executable identities. Finalization never manufactures missing carry, timestamps or sync facts from a completed session. Playback requires the game-executable identity, per-frame sync facts, and every carried field for games after the first. Files from another emulator build follow the same exact checks. The `configured` notice retains `playback: exact` and `recordedBy`. Any coordinate or combat hash difference stops playback and names the game, boundary, input offset and recorded round; the terminal native score must also match before success is reported. Take Control explicitly switches away from recorded playback and lets the changed fight end natively. Replay starts refuse the explicit list in `core/replay/pbd_replay_switches.h` unless `PBD_TEST_REPLAY_DIAGNOSTICS=1`. That list does not cover every diagnostic execution control; see [environment controls](../environment-controls.md).

The spectator transport carries these same capsule bytes in a versioned envelope. The transport envelope is `pbd-game-start-capsule-envelope-1`: `{schema, game, sourceBoundary, build, capsule}`. `game` is 1–65535, sourceBoundary is u32, and build contains `emulatorSha256`, `gameExecutableSha256`, `capsuleSchema`. Envelope transport bounds belong to the launcher; the native capsule-start entry separately enforces its 256 KiB payload limit. Its identity is SHA-256 of canonical envelope bytes, excluding any identity field. The stream's existing generation/session admission binds the envelope; no session secret is serialized into it. The spectator transport owns fragmentation, delivery, retention and the spectator capability handshake.

The admitted `capsuleStart` metadata keeps `sourceSegment` at the initializer and records `inputSegment` from the paired confirmed input at `sourceBoundary + 1`. A transition into intro scene 8 or battle scene 16/17 can advance the segment once before that input. Both segment numbers stay within 0–255. Older metadata without `inputSegment` requires the initializer's segment for its first input. The launcher and native channel check the first input against this metadata, which participates in the native binding digest. The envelope, native source coordinates and frame facts retain their original bytes.

For a late join, the spectator channel supplies the current game's envelope and the subsequent ordered inputs and original sync facts. The replay player validates and initializes that game at input offset zero. Source boundary coordinates remain recorded coordinates even when local playback starts from zero. The channel holds the capsule until every dependent input is consumable and discards an older generation. Ordered delivery uses the `spectator-native-2` capability; older watchers remain on `spectator-native-1` and receive no capsule message. Capsule bytes travel separately from ordinary control JSON, whose smaller cap remains unchanged; the envelope identity is bound before dependent inputs.

A missing or refused capsule refuses the player's capsule initialization. The spectator channel then falls back to its full stream from the clean local start. It never substitutes another game's capsule. This fallback belongs to the spectator channel; the independent replay player always consumes its own game file and has no earlier-game fallback.

The native capsule-start reader returns `capsule_start_*` refusal codes for invalid identity, values or JSON,
and `throw_break_rule_retired` for an unsupported recorded rule. Failed carry writes, readback or sync checks
stop playback; acceptance never supplies guessed state. Stored schema names and `qualified` values remain
compatibility fields.

## Execution limits

Resource ownership, stock initializer body checks, carry resolution/readback, scheduler checks, every recorded
sync fact and terminal score remain execution gates. A failed gate stops playback; it does not select guessed state.

## Compatibility examples and ownership

The launcher's separate `product/replay-fixtures/game-start-capsule/` examples cover canonical bytes, content
identity, unsigned retained bits and generator shapes. That directory is outside this repository. Native carry
tests under `rpcs3/tests/pbd` exercise the field schemas and values through the local codec; spectator channel
tests exercise the native transport boundary.

The replay side owns the capsule format and its reader; the spectator side owns transport, the capability handshake and the watcher's fallback. Each side has its own tests.
