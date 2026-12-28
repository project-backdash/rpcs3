# Round-start capsules

A replay file can hold the state at the start of every round, taken just before the game's own round initializer runs. The viewer uses two
values from it: `inputOffset`, where the round starts in the inputs, and `throwBreakLookahead`, the setting of the throw-break rule from there
on. Choosing a round plays quickly up to its first frame. The rest is what a round could be started from without playing the ones before it; the
emulator records and checks it, but starts no round from it. The recorder keeps writing it because the reader refuses the whole file when a
capsule lacks a part that its schema names, and older versions read the same files. The entries are optional: a game without them plays from its
start, and the viewer learns where a round starts when the game reaches it.

Source, below `rpcs3/Emu/PBD/`: `emulator/replay/pbd_live_replay.cpp` writes them, `core/replay/pbd_replay_game_file.cpp` reads them.

## When a capsule is taken

| `initializer` | The game is about to | Used as |
| --- | --- | --- |
| 4 | Start round 1 | `ready` of round 1 |
| 6 | Clear away the last round | `cleanup` of a later round |
| 5 | Start a later round | `ready` of a later round |

The recorder leaves a round out, and records the game on, when:

- a value of its position or its generators cannot be read (when only `carryOver` cannot, the round stays, as `-draft-1`),
- the [throw-break rule](game-start-capsule.md) still tracks a press it moved, or
- the line would be longer than 65,536 bytes. A stage with many background characters can do this, because each point carries them.

## The entry

Entries stand in `roundCapsules` of the [game file](game-start-capsule.md), at most 32, in the order of the rounds.

| Field | Value | Meaning |
| --- | --- | --- |
| `schema` | `pbd-round-start-capsule-draft-2` or `-draft-1` | 2: both points have `carryOver`. 1: positions only. |
| `anchor` | `before-native-round-initializer` | |
| `round` | 1 to 32 | Grows from entry to entry |
| `cleanup` | null or a point | Null for round 1, a point for every other round |
| `ready` | a point | |
| `throwBreakLookahead` | optional, only in draft 2 | Setting of the throw-break rule |
| `qualified` | false | Fixed |

A point:

| Field | Limits | Meaning |
| --- | --- | --- |
| `initializer` | 4, 5 or 6, as above | |
| `nativeOrdinal` | `round` minus 1 | The game's own number of the round |
| `frameCounter` | 32 bits | The game's frame counter before the initializer |
| `inputOffset` | An existing frame | Position in the inputs. `cleanup` comes before `ready`, and `ready` after that of the round before. |
| `sourceSegment` | That of the input at `inputOffset` | |
| `spawnSelector` | not checked, may be missing | The game's value for where the fighters stand. It is recorded only; playback does not use it. |
| `scoreResult` | Two pairs | Rounds won, 0 to `roundsToWin` minus 1, and the last result, -1 to 2 |
| `generatorContext` | an object | The random numbers, as in the game-start capsule |
| `carryOver` | draft 2 | What the fighters and the stage keep between rounds, as in the game-start capsule, with every field present |

Reading refuses the file with `replay_round_capsule`, `replay_first_round_cleanup`, `replay_round_cleanup_order`, `replay_round_order`,
`replay_round_position`, `replay_round_score`, `replay_round_carry_over`, `replay_round_throw_break` or `throw_break_rule_retired`. The contents
of `generatorContext` are not checked. Playback writes neither them nor `carryOver` into the game: it takes only a round's place in the inputs,
its number and its throw-break rule.

Draft 1 stays readable.

## Background characters

`carryOver.backgroundCharacters` (`pbd-background-characters-1`) holds the people behind the fight:

| Field | Limits | Meaning |
| --- | --- | --- |
| `count` | 0 to 126 | As many as the stage's own table has |
| `characters[].kind` | 32 bits | Which character |
| `characters[].words` | 8 numbers of 32 bits | State of its controller, by ascending offset |
| `characters[].quiet` | 32 bits | |

They are needed because what these characters do uses up random numbers. Before anything is written, the count and every kind must match the
stage that is loaded: `native_match_background_count`, `native_match_background_kind`. Then the nine numbers of each are written and read back.
A file without the block leaves the characters as they are.

## Projection distance

`carryOver.stageProjection` (`pbd-stage-projection-1`) has one number, `distanceF32Bits`: the bits of a positive, finite 32-bit float. It is the
camera's distance to the projection plane of the frame before. The game still uses it for one frame, to decide which background characters move,
and these use up random numbers.

A file from before this field may have it hidden in `stageCamera`: when its two matrices agree, the distance is computed from them in the same
order as the game does it. The recorded value goes first. Without either, the game keeps what it has.

## Tests

`rpcs3/tests/pbd/`: `replay_game_file_test.cpp`, `replay_load_test.cpp`, `replay_difference_test.cpp`, `replay_background_test.cpp` and
`replay_projection_test.cpp`.
