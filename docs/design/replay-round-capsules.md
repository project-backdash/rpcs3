# Round-start capsules

The viewer implements round reconstruction through the stock round initializer, using recorded state without loading a savestate or executing earlier rounds. A recorded entry alone does not make a round available: admission, resources, owner checks and the resumed sync check must all succeed.

## Current recording

The live recorder observes initializer arguments 4 (first round), 6 (later-round cleanup) and 5 (later-round ready). `pbd_live_replay::capture_round` records the native ordinal, game frame counter, input offset, source segment, spawn selector, score/result pairs, generator context and the typed actor carry available immediately before each initializer. A later-round entry pairs its cleanup and ready observations in that order.

When ready carry is available, and cleanup carry is available for a later round, the recorder emits `pbd-round-start-capsule-draft-2`. Otherwise it retains coordinate-only `pbd-round-start-capsule-draft-1`. Both schemas remain `qualified: false`. Unreadable coordinates omit the entry while ordinary game recording continues; missing carry never becomes an invented complete point.

## Draft-2 recording

The enclosing per-game file and its game-start capsule retain their formats. Draft-2 uses the same `round`, `anchor`, `cleanup`, `ready` and `qualified: false` members as draft-1. Each point adds `carryOver` through the production game-carry codec, with the same named fields, widths, ranges and typed reference representations as game-start carry. Guest pointers, native resource objects and savestates are not persisted.

Carry and generators are recorded on the same owner thread before each native initializer. First-round kind 4 has no cleanup point. Later rounds require kind 6 followed by kind 5 at distinct, ordered input offsets. Both points use the same native ordinal and source game. The next game's journal cannot inherit an unfinished point.

Selection, game rules, session seed and build identities remain in the parent game-start capsule. A round entry belongs to that file and game. Per-frame sync facts remain the authority for the reconstructed result. The initializer's saved frame counter is distinct from the first resumed input's recorded key-read counter: after the stock initializer returns, reconstruction restores the latter from the sync fact at `inputOffset`, rather than substituting the pre-initializer value.

The recorder bounds the whole journal row, including the round entry and newline, to 65,536 bytes. The completed-file reader has no separate 64 KiB round-entry gate; its file/node/string bounds apply. The file admits at most 32 rounds and 100,000 inputs within 16 MiB. The replay parser has a separate bounded node allowance for one input segment per frame plus the game and round capsules; it does not inherit the smaller set-channel allowance.

`round` is 1–32, strictly increasing, with strictly increasing ready input offsets.
`anchor` is `before-native-round-initializer` and `qualified` is required false. Every point names
`initializer`, `nativeOrdinal` (round minus one, at most 31), `frameCounter`, `inputOffset`,
`sourceSegment`, `spawnSelector`, `generatorContext` and `scoreResult`. Its input offset must exist
and its segment must equal that input's segment. Each side's score/result pair has a score below
`roundsToWin` and result -1, 0, 1 or 2. Round 1 requires ready kind 4 and null cleanup; later rounds
require cleanup kind 6 before ready kind 5. Draft-2 requires decodable `carryOver`, including history,
flow, records and every `carried_fields` member, at both required points. Generator content is validated
when the emulator constructs its restore points; the file parser itself requires a generator object.

## Background characters

Game-start carry and round points can include `backgroundCharacters` with schema `pbd-background-characters-1`.
The count and table-ordered entries contain each character's kind, eight raw controller words in ascending offset
order, and its raw quiet word.
Capture reads the current stage's pointer table at the existing pre-initializer carry point, after resource loading;
a changed-stage Rematch therefore records the new stage's constructed objects. No guest pointer is serialized.

Replay and spectator direct starts restore the block beside the camera and effect controller. Round restoration uses
the same data at its authenticated owner boundary. Apply resolves the local table and validates the full count and
every kind before writing anything, refusing with `native_match_background_count` or `native_match_background_kind`
for mismatches. Unreadable objects and failed write readbacks also refuse with named reasons. The scalar reader bounds
populations to the table's 126 slots. Absent blocks in old files cause no background reads or writes and add no required carry field.

Capture reads only. Apply writes exactly those nine words per character and reads them back; it executes no guest code,
draws no random number, and writes no generator, saved position, pointer or other state. Subsequent stock decisions can
consume different draws when corrected background state differs from a fresh boot: matching the original game's future
RNG sequence and sync hashes still requires the recorded sync checks during execution.

## Reading older files

The readers accept draft-1 coordinates and require complete typed carry in draft-2 points. A coordinate-only point cannot independently reconstruct a round: a request without its retained values returns `native_round_retained_values_not_recorded`. Unknown round schemas and malformed draft-2 entries refuse file admission. A valid game with absent round entries can still play from its game start; playback can capture missing complete points in memory, without replacing an original point.

The recorded emulator hash is provenance rather than an equality gate for native game-start or round-request admission. Another emulator build may attempt exact playback only with complete per-frame sync facts and, for game 2+, the required carried start. Any sync or terminal-score difference refuses playback. The **game executable** identity is a separate binding and must match the supported game program.

A round request adds requirements beyond game-start admission: the active runtime generation and game, an available recorded slot, complete ready/cleanup carry and generators, and a recorded entry counter at the saved input offset. Stale, repeated or competing requests are rejected. Scheduler/owner checks, resource and spawn-selector availability, generator style readback and the style-copying fighter's rebinding can leave a round unavailable even when its game plays normally. A reconstruction failure after guest mutation refuses playback instead of continuing from a partial restore.

## Reconstruction order

1. Bind the request to the current runtime generation, file identity, game and recorded round. Refuse missing points before mutating the game.
2. At the existing owner boundary, verify stock initializer bodies, scheduler state and resource ownership. Rebind the recorded round's styles, including the style-copying fighter's, through the stock resource path.
3. Resolve every typed carry reference against those owned resources. Validate the complete ready point and, for later rounds, the complete cleanup point before applying either.
4. For a later round, restore cleanup carry, scores/results, spawn selector and generators, then call kind 6. Restore ready carry and the remaining ready values, then call kind 5. For round 1, restore its ready point and call kind 4.
5. Read back the native score and re-anchor the source input offset after the stock initializer returns. Physical host boundaries stay monotone. Validate the first resumed boundary against its recorded sync fact before executing recorded or controlled input.
6. Publish `reconstructed` only after that resumed sync check succeeds. A missing or different sync fact refuses playback before Take Control executes a frame.

Recording supplies owner observations; the versioned readers reuse the carry codec, and direct playback performs resource validation and stock calls. Formats and round availability govern reconstruction.

## Execution limits

Codec/parser tests cover first-round and cleanup/ready pairs, retained fields, bounds, older coordinate-only entries and strict admission.

A reconstructed round must pass its recorded first-boundary sync check before reconstruction is acknowledged
or controlled input executes.
Validation must include recorded-set jumps 1 -> 3 -> 1 with every resumed sync field compared, including
inactive-region hashes and gate holds, plus a round with the style-copying fighter.


## Projection history

The optional `carryOver.stageProjection` field has schema `pbd-stage-projection-1` and one
`distanceF32Bits` unsigned word containing the exact positive finite float bits. It carries the
previous projection distance, a word outside the existing `stageCamera` block. The game builds its view
frusta from that distance before it replaces it with the current one. Restoring only the camera
therefore changes which background controllers advance and draw random values.

The recorder captures this word at the existing carry boundary. The replay restores and reads
back the one word before the stock match initializer, and at recorded round resume points.
The pointer to the word and the code that reads and writes it must match the supported executable.
Stock continues its own frustum calculations, random calls and clock updates.

At a later game's start, an older `stageCamera` can supply the prior projection when its two
saved matrices agree. Their quotient identifies the integral viewport width for each possible
stock scale. Playback uses the stock tangent and forward division to verify that width, then
evaluates the prior distance with the same multiplication order as the game. Only a
consistent distance can be recovered this way. The game supplies the tangent without advancing
the match or consuming random values.

The recorded scalar takes precedence. A first game and a round without recorded projection
continue with their existing state. The file format and camera schema are unchanged.
