# Game-start capsule and replay file

A game-start capsule holds what one game starts from: the picks, the rules, the random generators and the values the game before it left behind.
With it a replay or a spectator starts a fresh game at that point. No earlier game has to be played and no savestate is used.

The recorder takes the capsule on the game's own thread, immediately before the game's match initializer runs. Playback writes the named values
back at the same place and lets that initializer run.

| Part | File in `rpcs3/Emu/PBD/` |
| --- | --- |
| Recorder | `emulator/replay/pbd_live_replay.cpp` |
| Capsule reader | `emulator/replay/pbd_replay_capsule_start.cpp` |
| Carried values: fields and limits | `core/replay/pbd_replay_carry_codec.cpp` |
| Replay file reader | `core/replay/pbd_replay_game_file.cpp` |
| Starting the game from it | `emulator/replay/pbd_direct_match_configuration.cpp`, `pbd_direct_match_input.cpp`, `pbd_direct_match_carry.cpp` |
| Round starts | [Round-start capsules](replay-round-capsules.md) |

The launcher turns recordings into replay files, stores them and sends capsules to spectators. It belongs to another repository.

## Versions

| Schema | Written when | Read |
| --- | --- | --- |
| `pbd-game-start-capsule-draft-2` | The game has neither of the two below | yes |
| `pbd-game-start-capsule-draft-3` | The throw-break rule is on: the capsule then holds `throwBreakLookahead` | yes |
| `pbd-game-start-capsule-draft-4` | A player wears a custom costume: that player then holds `look` | yes |

The reader refuses a schema that does not fit its fields. The word "draft" and `qualified: false` are part of the stored format and will stay:
old replays must open.

Numbers are unsigned. A name that ends in `Bits` is the exact bit pattern of a signed or floating point value.

## Capsule

As text a capsule is at most 256 KiB of JSON with at most 16,384 values and 65,536 bytes in one string. Duplicate names and invalid UTF-8 are
refused. Fields that this page does not name are ignored.

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `schema` | text | One of the three above |
| `anchor` | `before-native-match-initializer` | The place it was taken |
| `initializer` | 2 | A new game. The recorder may also write 8, which no reader accepts. |
| `sessionSeed` | 1 to 4294967295 | Must equal the seed of the session that plays it |
| `players` | two objects, optional | Left and right, below |
| `selection` | object | Below |
| `hostContext` | object | Below |
| `generatorContext` | object | [Random generators](#random-generators) just before the match initializer |
| `carryOver` | object | [Values from the game before](#values-from-the-game-before) and [rules](#rules-and-the-style-step) |
| `throwBreakLookahead` | object, draft 3 or 4 | `version` 2, `left` and `right` 0 to 6, `techRolls` true or absent. Not both sides 0. |
| `rankScreens` | object, optional | What the game's Ranked screens show. Unreadable: none. |
| `placements` | two objects or null, optional | Placement games: `done` 0 to `total`, `total` 1 to 10 |
| `nativeResourceState` | null | Not read |
| `qualified` | false | Must be false in a replay file |

`players`:

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `id`, `name` | text | Not read from a capsule. A replay file names its players in `match`. |
| `fighter`, `costume` | 16 bits | Not read |
| `row` | 0 to 84 | Written equal to the row in `selection`. Not read. |
| `rank` | 0 to 36, optional | The rank the life bar shows |
| `wins`, `losses` | 0 to 99999, optional | The record the life bar shows. Unreadable: zeros. |
| `look` | object, draft 4 | `slot` 1 to 10 and `bytes`: a [custom costume](../custom-costume-records.md) of the same row |

`selection`:

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `leftRow`, `rightRow` | 0 to 84 | The two fighters |
| `allowJinpachi` | true or false, optional | Absent means true. When false, neither row may be the banned character. |
| `stage` | 0 to 13, 15, 17 to 34 or 37 | The stages that can be loaded directly (`core/match/pbd_stage_rule.h`) |
| `roundsToWin` | 1 to 5 | Must equal the rule bytes below |
| `roundTimeIndex` | 0 to 4 | Must equal the rule bytes below |

`hostContext`:

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `matchReseedsBefore` | 32 bits | Games started in the recorded session so far. Playback numbers its game from here, because the number is part of the seed. |
| `mobBatchesBefore` | 0 to 4096 | Groups of background characters created so far. Playback loads the stage again and must reach this number. |
| `segmentCounter` | 32 bits | The game's frame counter |
| `sourceSegment` | 32 bits | The recording's segment. The spectator channel checks it; a replay does not. |

## Random generators

| Field | Value | Meaning |
| --- | --- | --- |
| `sharedLibc140Hex` | 280 hex digits | The C library's generator: 4 bytes of seed, 136 bytes of state |
| `flowLcg` | two 32-bit numbers | The generators of the game flow. The second is 0 in a game start: the match initializer seeds it before anything draws from it. |
| `mt` | `index` 0 to 624, `words` with 624 numbers | The Mersenne Twister |
| `network` | `matchSeedLcg`, `state`, `count` | The generator used for match seeds |
| `mokujin` | `stylesHex` 36, `eligibilityHex` 16 hex digits | The styles given to the copying fighter, and which characters are unlocked |

The recorder also writes `mt.stableSample`, `mt.globallyCoherent` and `inventoryExhaustive`, which are not read. It samples the Mersenne Twister
twice and records nothing when the two differ.

## Values from the game before

Each value is an object with a `schema` and the fields below. A value that is present must be whole and valid. All values except
`vsMatchHistory` must be present in a replay of game 2 or later: `replay_previous_game_carry_required`. In game 1 an absent value keeps what a
fresh game has.

"Pair" is left and right. "Triple" is x, y and z.

| Name | Schema | Content |
| --- | --- | --- |
| `vsMatchHistory` | `dr-vs-match-history-draft-1` | `completedGames` 32 bits, `wins` pair of 16 bits |
| `actorPlanarTerms` | `dr-actor-planar-terms-draft-1` | `s32Bits` pair of two |
| `descriptorDerivedFlag` | `dr-descriptor-derived-flag-draft-1` | `value` 0 to 255 |
| `actorTransformSum` | `dr-actor-transform-sum-draft-1` | `f32Bits` pair |
| `actorDescriptorCode` | `dr-actor-descriptor-code-draft-1` | `codes` pair of 16 bits |
| `actorDescriptorDeltas` | `dr-actor-descriptor-deltas-draft-1` | `s16Bits` pair of two |
| `actorReactionCursor` | `dr-actor-reaction-cursor-draft-1` | `ports` pair of references, below |
| `actorMotionStep` | `dr-actor-motion-step-draft-1` | `f32Bits` pair of two |
| `actorLastReactionCode` | `pbd-actor-last-reaction-code-1` | `codes` pair of 16 bits |
| `actorReactionConditions` | `pbd-actor-reaction-conditions-1` | `command11e`, `command22` pairs of 0 or 1 |
| `actorBoneSegments` | `pbd-actor-bone-segments-1` | `ports` pair of four `startF32Bits`, `endF32Bits` triples |
| `actorReactionResult` | `pbd-actor-reaction-result-1` | `ports` pair of references, below |
| `actorHitContacts` | `pbd-actor-hit-contacts-1` | `ports` pair of two: `endF32Bits`, `deltaF32Bits` triples, `sphereIndex` 0 to 13 |
| `actorSegmentDeltas` | `pbd-actor-segment-deltas-1` | `ports` pair of `ownF32Bits`, `copiedF32Bits` triples |
| `actorPriorLife` | `pbd-actor-prior-life-1` | `fixed16Bits` pair |
| `actorReactionScalar` | `pbd-actor-reaction-scalar-1` | `f32Bits` pair |
| `actorPreviousBlendWeight` | `pbd-actor-previous-blend-weight-1` | `f32Bits` pair |
| `previousGameFlow` | `pbd-previous-game-flow-1` | `words`: a 32-bit number, the side that won and the other side (0 or 1), and that side's wins in a row before and with the last one (0 to 999) |
| `actorRecords` | `pbd-actor-records-1` | `bytesHex`: both fighters' records, 4,512 bytes |

Four more belong to the background. They are optional in every game, because older recordings do not have them:

| Name | Schema | Content |
| --- | --- | --- |
| `stageCamera` | `pbd-stage-camera-1` | `bytesHex` 2,128 bytes, `koCameraVariant` 0 to 2, `fadeWord` |
| `stageProjection` | `pbd-stage-projection-1` | `distanceF32Bits`, a positive finite value |
| `effectController` | `pbd-effect-controller-1` | `bytesHex` 80 bytes |
| `backgroundCharacters` | `pbd-background-characters-1` | `count` 0 to 126 and that many `characters`, each `kind`, eight `words`, `quiet` |

### References into a fighter's data

Two of the values are pointers in the game's memory. For these a capsule holds no address. It holds where the pointer leads inside the
fighter data that the game loads:

| Value | Kinds | Fields |
| --- | --- | --- |
| `actorReactionCursor` | `kind` `none` | none |
| | `kind` `records80` or `samples16` | `index`, `byteOffset` (even; 0 to 79, for samples 0), `bankStyle` |
| | `kind` `bankOffset` | `base`, `byteOffset` (even), `bankStyle` |
| `actorReactionResult` | `origin` `none` | none |
| | `origin` `commandGroup` or `recordEntry` | `index`, `bankStyle` |
| | `origin` `dataPrefix` | `byteOffset` (a multiple of 4), `bankStyle` |
| | `origin` `bankOffset` | `base`, `byteOffset` (a multiple of 4), `bankStyle` |

`base` is `opposing` or `own` (the data the fighter uses now), `stockLeft` or `stockRight` (the data in that side's fixed place) or `executable`
(a table of 32 bytes in the game program, with `bankStyle` 0). An offset stays inside its data. Playback finds the place in the data it has
loaded, writes the pointer and reads it back.

In a mirror match both fighters use the data in the left side's place, and nothing fills the right side's. A fighter can still point into
that place, at data of the pairing before that a fresh game never loads. `stockRight` then covers the whole place under the style both use.

`actorRecords` does hold addresses, as the game had them, and playback writes them back exactly, since every frame's hash covers them. Those
of a fighter's last moves can lie behind the end of the data now loaded, when the game before had longer data in the same place. Playback
accepts them anywhere in the two fixed places after the header, as long as the game can read the whole place. The match does not depend on
what they point to.

### Values that are not checked

Playback checks a value where a wrong one would send the game outside its own tables: the addresses above, and in `actorRecords` the side, the
controller port, the number of hits that the running move has listed (0 to 7), the number of bone segments and the sphere of each hit contact.
These go into the game's memory as the file has them:

| Value | What the game does with it |
| --- | --- |
| `vsMatchHistory` | Adds to the counts |
| `actorRecords`, every other byte | Positions, speeds, timers and flags. The game sets or checks each other field known to name a place in a table before it uses it. |
| `stageCamera` | Goes on from its positions, matrices, mode and counters. The block also has the last game's three camera actions, with addresses and an index; the match initializer clears them before the game reads them. |
| `fadeWord` | Compares it with zero |
| `effectController` | Counts its first three words down as cooldowns, takes the frame phase modulo ten and uses the rest as sums and angles of 16 bits |
| `words` and `quiet` of a background character | Uses them as positions and flags. The `kind` must be that of the character the stage has in that place. |
| `previousGameFlow`, the first word | No use is known |
| Words of the generators | Any number is a possible state. The game keeps the index into the C library's table inside it; `mt.index` is at most 624. No use of the `network` words is known. |
| `eligibilityHex` | Reads single bits |
| `roundOptionBytesHex`, and `gameRuleWordsHex` but for the round time, the rounds to win, the most rounds (at most 9) and the mask of players (two bits) | Uses them as settings |

The recorder copies all of these from the game. For the floats and timers in `actorRecords` and `stageCamera` it is not known which numbers the
game can leave there, or whether every float is finite, so playback refuses none. A limit needs the code that writes each one.

## Rules and the style step

These fields are in `carryOver` too:

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `nativeOrdinal` | 0 to 32 | The game's own start number |
| `appliedHandicapPercent` | two numbers, 1 to 200 | The handicap of each side |
| `roundOptionBytesHex`, `roundsOptionHex`, `gameRuleWordsHex` | 26, 2 and 88 hex digits | The match rules as the game holds them |
| `nativeReplayFlag` | 0 | Another value is refused |
| `nativeInputContext` | `schema` `dr-native-keyread-clock-draft-1`, `counter` | The input clock. Compared and logged, never written. A spectator requires it. |
| `styleProducer` | object | The game's state before it chose the copying fighter's styles |
| `styleProducerBoundary` | 32 bits | Not read |

`styleProducer` holds its own `generatorContext`, `nativeOrdinal` 0 to 32, `nativeReplayFlag` 0, `leftRow` and `rightRow`. The rows must equal
those of `selection`.

## Capsule refusals

| Reason | Part |
| --- | --- |
| `capsule_start_extent`, or one of the JSON reader such as `json_limit` | Size or JSON |
| `capsule_start_identity` | `sessionSeed`, `initializer`, `schema` or `anchor` |
| `capsule_start_players`, `capsule_start_ranks`, `capsule_start_placements` | `players`, `rank`, `placements` |
| `capsule_start_throw_break`, `throw_break_rule_retired` | `throwBreakLookahead`, or its version 1 |
| `capsule_start_selection` | `selection` |
| `capsule_start_look`, `capsule_start_look_schema`, `custom_catalogue_rejected` | `look`, or no usable costume catalogue |
| `capsule_start_carry` | A value from the game before |
| `capsule_start_handicaps`, `capsule_start_input_clock`, `capsule_start_style_producer`, `capsule_start_rules` | The field with that name |
| `capsule_start_invalid` | A missing field, or anything else |

After that a value that cannot be written and read back, a different number of background groups or an unexpected step of the game's loading stops
the start with its own reason. Nothing is guessed and no other game is started instead.

## Recording

With `PBD_REPLAY_V2_RECORD=1` the emulator writes one file for each game, `game-<N>.partial.jsonl`, with one JSON object in each line:

| `type` | Written | Fields |
| --- | --- | --- |
| `game_start` | first | `draftRevision` 2, `source`, `recordedAt`, the sync encoding names, `game`, `generation`, `boundary`, the game's hash, `capsule` |
| `round_start` | at each round | `game`, `boundary`, `capsule` (a [round capsule](replay-round-capsules.md)) |
| `input` | each confirmed frame | `boundary`, `sourceSegment`, `counter`, `leftDigital`, `rightDigital`, `syncFacts` |
| `alignment_gap` | a frame without input | `boundary`, `sourceSegment` |
| `game_end` | last, when the game ended | `game`, `boundary`, `scoreLeftHex`, `scoreRightHex`, `resultQualified` false |
| `game_incomplete` | last, when the recording stopped | `game`, `confirmedThrough`, `reason` |

- `syncFacts` is the 48-byte [sync record](spectator-wire.md#sync-record) as base64url.
- A line is at most 65,536 bytes and a file at most 64 MiB. A round start that is too large is left out and the game is still recorded.
- Lines are written by a thread of their own. A fault in one game's file costs that game's recording only.
- The match continues when a recording stops.

## Replay file

The launcher makes one `.pbdreplay` file from each complete recording. The reader checks:

| Part | Rule |
| --- | --- |
| File | An absolute path, 1 byte to 16 MiB, not changed while it is read, with the expected SHA-256 when one is given |
| JSON | At most 1,262,144 values, 6,400,000 bytes in one string |
| `format`, `version`, `draftRevision` | `pbd-replay-v2`, 2, 2 |
| `build.gameExecutableSha256` | The one supported game program |
| `build.emulatorSha256` | 64 lower-case hex digits. It says who recorded the game. Another emulator build is accepted. |
| `build.capsuleSchema` | The capsule's own schema |
| `games` | Exactly one |

In the game:

| Field | Rule |
| --- | --- |
| `number` | 1 to 65535, equal to `match.number` |
| `match.endReason`, `match.resultQualified` | `completed`, false |
| `match.score`, `match.winner` | One side has `roundsToWin`, the other less, and `winner` is that side |
| `match.roundsToWin`, `match.stage` | As in the capsule |
| `match.players.left.name`, `match.players.right.name` | Optional. Shown up to 16 bytes; text that cannot be shown names nobody. |
| `capsule` | The game-start capsule |
| `inputStream` | At least one segment, below. At most 100,000 frames in all. |
| `timeline` | `ticks` and `endTick` equal the number of frames, `qualified` false |
| `syncFacts` | `encoding`, `definition` and `data`: 64 base64url characters for each frame |
| `roundCapsules` | At most 32 |

A segment of `inputStream` has `startTick` (the frames before it), `ticks`, `counter` (the frame counter at its first frame), `sourceSegment` and
`changes`. A change is `[offset, left word, right word]`. The first one has offset 0 and the offsets grow.

Every sync record must have the segment of its frame and follow the one before without a gap. Its scene is 8, 16 or 17. In the fight, scenes 16
and 17, its hash mask is 7. A file without sync records is refused with `replay_sync_facts_required`.

`PBD_REPLAY_V2_GAME` names the file. It plays in a session of its own, without a peer, with the seed of the capsule. The emulator does not start
a replay while one of the switches in `core/replay/pbd_replay_switches.h` is set (`replay_test_switches`).

## While a replay plays

| Difference from the recording | Result |
| --- | --- |
| Segment, frame counter, scene or hash mask | Playback stops: `native_replay_coordinate_mismatch` |
| A hash of the game's state | Noted once as `sync_hash_differs`. The replay plays on with the recorded inputs. |
| The final score, different or unreadable | Noted if it differs. The replay ends as usual. |
| The recorded inputs end before the game does | Playback stops: `recorded_input_end_before_native_game_end` |

`PBD_REPLAY_EXACT=1`, which only a diagnostic build reads, stops playback at a different hash or score as well. The event `configured` says
which rule runs (`playback` is `inputs` or `exact`) and which build recorded the file (`recordedBy`).

Take Control leaves the recording: from then on the fight ends in its own way and nothing is compared.

## For a spectator

A spectator who joins late gets the capsule of the current game, the inputs from there on and their sync records. The capsule travels in an
envelope, `pbd-game-start-capsule-envelope-1`:

| Field | Value |
| --- | --- |
| `schema` | `pbd-game-start-capsule-envelope-1` |
| `game` | 1 to 65535 |
| `sourceBoundary` | 32 bits |
| `build` | `emulatorSha256`, `gameExecutableSha256`, `capsuleSchema` |
| `capsule` | The capsule |

The launcher and the service own the envelope: its size, delivery and identity. The emulator gets the capsule itself in the
[session file](spectator-wire.md#session-file) and reads envelopes only inside a [paired start](paired-game-start.md). A capsule that is
refused ends that spectate; which game or stream comes next is the launcher's decision.

## Tests

`rpcs3/tests/pbd/`: `replay_carry_codec_test.cpp`, `replay_game_file_test.cpp`, `replay_load_test.cpp`, `replay_actor_records_test.cpp`,
`replay_background_test.cpp`, `replay_bank_offset_test.cpp`, `replay_projection_test.cpp`, `replay_resource_reference_test.cpp`,
`replay_difference_test.cpp` and `replay_switches_test.cpp`.
