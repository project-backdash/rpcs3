# Session input files and mismatch records

Two formats of test and problem files: an older text file with the inputs of a session, and the binary file that holds both sides of a difference
between two games.

## Session input file

`PBD_SESSION_REPLAY` names a file from which a diagnostic build plays both players without an opponent. The replay files of players have
[another format](game-start-capsule.md). Source: `rpcs3/Emu/PBD/core/input/pbd_input_script_format.h`, limit 64 MiB.

Lines are ended by a line feed, with or without a carriage return. Empty lines and lines that start with `#` are skipped. Fields are decimal and
separated by spaces or tabs.

| Line | Fields | Meaning |
| --- | --- | --- |
| Header, first | `pbd-tape-1` or `DR2026_SESSION_REPLAY 1` | Both name the same format |
| `seg` | segment, offset, player 1, player 2 | From this frame of this segment on, the two pads hold these values, 0 to 65535 |
| `sync` | segment, frame counter | The game's frame counter at the start of the segment. Once for each segment. |

- Within a segment the offsets must grow. A wrong line refuses the file with `session_replay_invalid_row`, a file without inputs with
  `session_replay_empty`.
- A segment is what lies between two scene changes, as in a session of two players. Because inputs are found by segment and offset, a loading
  screen of another length does not shift them.
- At each segment the frame counter is set from the `sync` line, and the random numbers of the menus from `PBD_MATCH_SEED`.

## Mismatch record

Two games compare checksums of their confirmed steps. At the first difference that ends the set each writes `mismatch-<tick>.bin` into the folder of its trace, once
in a session. Comparing the two files shows which bytes differ. One address in each fighter, the root of
its bones, may differ without harm (`combat_pointer_spans`); the checksum leaves it out. Source: `rpcs3/Emu/PBD/core/session/pbd_mismatch_bundle.h` and
`pbd_mismatch_transition.h`.

| Part | Size in bytes | Content |
| --- | --- | --- |
| Magic | 8 | `DRMM0002` |
| Step | 4 | The step that differs |
| Records | 8,232 each, at most 17 | The sixteen steps before it and the step itself, as far as the ring of 128 steps still has them |

A complete file has 139,956 bytes. An older `DRMM0001` file has the same parts without the observations.

| Part of a record | Size in bytes | Content |
| --- | --- | --- |
| Step | 4 | |
| Region 0 | 4,512 (`0x11a0`) | The two fighters |
| Region 1 | 3,156 (`0xc54`) | From `game_mode_address` on: mode, scene and flow of the round |
| Region 2 | 128 (`0x80`) | From `input_history` on: the held and pressed buttons |
| Observations | 432 | Below. They are not part of the checksums. |

Numbers of the host are little-endian. Values copied from the game keep the game's big-endian order.

### Observations

A record is taken at the start of its step. What a step did therefore shows in the record of the next one.

| Offset | Size | From | Content |
| --- | --- | --- | --- |
| 0 | 8 | host | Clock reads of the game |
| 8 | 8 | host | Extra vertical blanks sent |
| 16 | 8 | host | The game's time at the start of the frame |
| 24 | 8 | host | How long the step took, in ns. 0 when it did not finish. |
| 32 | 8 | host | Last flip the renderer reported |
| 40, 48 | 8 each | host | File reader and decoder: value of the semaphore they wait on, and the last step after which they waited again |
| 56 | 4 | host | Which of the values below could be read, one bit each |
| 60 | 8 | game | Phase now and next, `current_phase` |
| 68 | 18 | game | Styles, `generated_styles` |
| 86 | 8 | game | Character unlocks, `character_unlocks` |
| 94, 98, 102 | 4 each | game | `post_ko_state`, `round_state`, `descriptor_pointer` |
| 106, 110 | 4 each | game | `input_blocked`, `replay_mode_flag` |
| 114, 116 | 2 each | game | Length of each fighter's animation |
| 118 | 32 | game | Four frame and vertical blank numbers from `vblank_count` |
| 150 | 8 | game | Two input counters from `input_ring_written` |
| 158, 178 | 20 and 8 | game | `stream_request`, `stream_result` |
| 186 | 4 | game | `rsx_handshake` |
| 190, 191 | 1 each | host | One bit for each resource that is ready, and a zero |
| 192, 240, 288, 336 | 48 each | both | Four resources: for each side the normal and the alternate one |
| 384, 388 | 4 each | host | How often the game asked the reader and the decoder in the step before |
| 392 | 24 | host | The first answers of the reader, 4 bytes each |
| 416 | 16 | host | The first answers of the decoder, 1 byte each |

The addresses behind these names stand in `core/game/pbd_game_addresses.h` and `core/game/pbd_supported_game.h`.

- A semaphore value below zero counts the threads that wait. -2147483648 means unknown, 4294967295 that no work was seen yet.
- Bits at 56: 0 to 12 the values from 60 to 110 and from 118 to 186 in this order, 13 and 14 the two lengths, 15 the frame's time, 16 that the
  answers at 384 belong to the step directly before.
- When there were more answers than places, the last place holds the last answer.

A resource:

| Offset | Size | From | Content |
| --- | --- | --- | --- |
| 0 | 4 | game | Group |
| 4 | 1 | host | Place in the table, 200 when there is none |
| 5 | 1 | host | Which parts could be read: 0 group, 1 handle, 2 entry, 3 serial matches, 4 rest of the entry, 5 decoder job |
| 6, 7 | 1 each | game | Tries, state of the job |
| 8, 12 | 4 each | game | Handle: address and serial |
| 16, 20 | 4 each | game | Entry: table and serial |
| 24, 28, 32, 36 | 4 each | game | State (7 is ready), frames, sub-state, detail |
| 40, 44 | 4 each | game | Job and its detail |

## Tests

`rpcs3/tests/pbd/`: `input_script_format_test.cpp` and `diagnostic_file_test.cpp`.
