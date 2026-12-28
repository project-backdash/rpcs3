# Spectator channel

A spectator's game replays a live set from the players' confirmed inputs. The launcher receives the set from its service and hands it to the
emulator as numbered files in one private folder, `PBD_SPECTATOR_CHANNEL`. The emulator answers with numbered files in the same folder.
It opens no connection to the players or the service.

This page is the format of those files. The code is in `rpcs3/Emu/PBD/core/match/`:

| Part | File |
| --- | --- |
| Session file | `pbd_spectator_manifest.cpp`; a paired start in `pbd_paired_game_start.cpp` |
| Input packets | `pbd_spectator_packet.cpp` |
| Reports and button presses | `pbd_spectator_reports.cpp` |
| Reading and writing numbered files, as in the [set channel](set-channel.md) | `core/util/pbd_numbered_files.cpp` |
| The set as it is played | `pbd_spectator_local_channel.cpp` |
| Controls | `pbd_spectator_channel_controls.cpp` |
| The spectator's screen and controller | `pbd_spectator_ui.h` |
| Sync record | `pbd_sync_facts.h` |

The session set-up and the held game are in `rpcs3/Emu/PBD/emulator/match/pbd_spectator_session.cpp`.

The launcher and the service belong to another repository. The path from the players' games to the spectator's launcher, with its own limits, is
documented there. What a player's game publishes is [the last section](#what-a-player-publishes).

## Files

| File | Written by | Content |
| --- | --- | --- |
| `spectator-session.json` | launcher | Which set, which build and which start. Read once. |
| `spectator-input-<N>.bin` | launcher | Confirmed frames, 1 to 120 in each packet. |
| `spectator-control-<N>.json` | launcher | Game starts and ends, and everything the screen shows. |
| `spectator-native-<N>.json` | emulator | Reports: what was received, played and refused. |
| `spectator-pad-<N>.json` | emulator | Button presses of the spectator's own controller. |
| `spectator-standby.json`, `spectator-standby-end.json` | emulator | A held game that is ready, or that ended without a session. |

- `N` starts at 1 in every numbered series and grows by one. A series runs on through every game of the set.
- The emulator reads only file `N + 1` of a series, so a late file is waited for and never skipped.
- It looks for new files every 5 ms while it waits for input, and every 10 ms in a held game.
- A control or packet that the system refuses to open is tried again for one second, because the launcher may be putting it in place.
- A report or a button press is written to a temporary file and moved into place. It is never replaced.
- JSON files are at most 262,144 bytes, 8,192 values, 1,024 fields in one object, 4,096 bytes in one string and 16 levels deep. Duplicate field
  names and invalid UTF-8 are refused. The session file may hold 16,384 values and longer strings.

## Session file

`spectator-session.json` has schema `pbd-spectator-session-1`, or `pbd-spectator-session-2` when it holds a paired start.

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `generation` | decimal text, 1 to 16 characters | Names this spectate. 1 to 9007199254740991. Every other file repeats it. |
| `bindingDigest` | 64 lower-case hex digits | Binds the files to one set. Not all zero. Every other file repeats it. |
| `build`, `compat` | text, 1 to 128 bytes | The players' build and compatibility family, for information: only the launcher compares them. |
| `titleId` | text | The one supported title. |
| `emulatorSha256`, `checkpointSha256`, `recipeSha256` | 64 lower-case hex digits | The emulator, start state and start recipe this game must run. |
| `seed` | 1 to 4294967295 | The seed of the set. |
| `roundsPerGame` | 3 | Fixed. |
| `stageId`, `leftCharacterRow`, `rightCharacterRow` | 0 to 37, 0 to 84, 0 to 84 | Three numbers: fixed picks. Absent or null: picked in the game. |
| `syncEncoding`, `syncDefinition` | `pbd-sync-facts-v1`, `pbd-peer-sync-v3` | The [sync record](#sync-record). |
| `appliedEncoding` | `pbd-applied-pad-v1`, optional | The input packets hold the words the game used. `inputPolicy` is then required. |
| `inputPolicy` | object, optional | The start and input rules of the players' games, below. |
| `leftLook`, `rightLook` | object, optional | Fixed picks only: the [custom costume](../custom-costume-records.md) of each side. |
| `leftLookTable`, `rightLookTable` | text, optional | In-game picks only: each player's table of custom costumes. |
| `capsuleStart` | object, optional | Start in the middle of the set, below. |

`inputPolicy`:

| Field | Value | Meaning |
| --- | --- | --- |
| `sessionStartSkip`, `exitGate` | true or false | Whether the players' games run each rule. |
| `phaseDelay` | true or false | Must be there and is not used: the packets hold the words that the players' games used. |
| `keyedDraws` | false | A rule that no longer exists. A session that names it as true is refused. |
| `battleClockVersion` | 1 or 2 | The clock of the fight. |
| `menuHashMask` | 0 to 7 | Which hashes are compared in the menus. |
| `banJinpachi` | true or false, optional | The banned character cannot be chosen. |
| `directStart` | true or false, optional | The first game loads its fixed picks without a character select. |

The checkpoint named here is the one of the spectator's own installation: its bytes may differ from the players', the recipe may not.

The spectator's own game must run the same rules. A difference ends the spectate with `spectator_input_policy_mismatch` or
`spectator_keyed_draws_mismatch`. A session without `inputPolicy` has nothing to compare.

`capsuleStart` needs `PBD_SPECTATOR_NATIVE_2=1` and `appliedEncoding`:

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `capsule` | object | A [game start capsule](game-start-capsule.md). Its `sessionSeed`, source segment and `allowJinpachi` must match this session. |
| `gameNumber` | 1 to 19 | The game to spectate. |
| `sourceGame` | 1 to 65535 | The number of that game in the players' process. |
| `gameOrigin` | 0 to `sourceBoundary` | The players' boundary at which the game's stream begins. |
| `sourceBoundary` | 0 to 4294967294 | The players' boundary of the capsule. |
| `firstFrame` | 0 to 65535 | The first frame sent. At most `sourceBoundary + 1 - gameOrigin`. |
| `sourceSegment` | 0 to 255 | The players' segment of the capsule. |
| `inputSegment` | 0 to 255, optional | The segment of the first input: `sourceSegment` or one more. Absent means `sourceSegment`. |
| `pairedStart` | object, schema 2 only | The [paired start](paired-game-start.md). Needs `PBD_SPECTATOR_NATIVE_3=1`. |
| `recordingEmulatorSha256` | 64 hex digits, schema 2 only | The emulator that made the capsule. |

A session file that breaks a rule ends the session with `spectator_manifest_invalid` before the first game. The game writes the exact reason
to its log. Where one reason covers several fields, the first field that broke a rule follows it, as in `spectator_session_invalid: seed`.
A paired start names the first value that differs in the same way.

- `spectator_session_invalid`, `spectator_applied_encoding_invalid`
- `spectator_input_policy_invalid`, `spectator_input_policy_missing`, `spectator_direct_start_needs_fixed_picks`
- `spectator_capsule_invalid`, `spectator_capsule_identity_mismatch`, `spectator_capsule_look_mismatch`, `throw_break_rule_retired`
- `spectator_paired_start_required`, `spectator_paired_start_unavailable`, `spectator_paired_start_invalid`,
  `spectator_paired_start_build_family`

## Input packets

`spectator-input-<N>.bin` is little endian. A packet has 1 to 120 frames and is at most 9,696 bytes.

| Offset | Size | Field | Meaning and limits |
| ---: | ---: | --- | --- |
| 0 | 8 | magic | `PBDSPC1` and a zero byte |
| 8 | 8 | generation | The session's generation |
| 16 | 4 | game number | The game that is running |
| 20 | 4 | first frame | Number of the first frame in the game. Must equal the frames received so far. |
| 24 | 2 | frame count | 1 to 120. A game has at most 65,536 frames. |
| 26 | 2 | flags | 0, or 1 when each row holds applied words. Must be 1 when the session declares `appliedEncoding`. |
| 28 | 4 | packet number | `N` of the file name |
| 32 | 32 | binding | The bytes of the session's `bindingDigest` |
| 64 | 32 | payload hash | SHA-256 of all rows |
| 96 | 64 or 80 each | rows | One for each frame. 80 bytes with applied words. |

One row:

| Offset | Size | Field | Meaning and limits |
| ---: | ---: | --- | --- |
| 0 | 8 | left pad | Bytes 0 and 1: the buttons. Byte 2: the custom costume slot, 0 to 10. Bytes 3 to 7: zero. |
| 8 | 8 | right pad | As the left pad |
| 16 | 48 | sync record | The state of the players' game at this frame |
| 64 | 8 | left applied word | With flag 1. Bytes 0 and 1: the buttons the game used. Bytes 2 to 7: zero. |
| 72 | 8 | right applied word | As the left applied word |

Byte 2 of a pad is used only in a set with in-game picks and custom costumes. A slot above 10 is read as 0 there. In every other set the
byte must be zero.

| Refusal | Cause |
| --- | --- |
| `input_read_failed` | Not readable for a second |
| `packet_invalid` | Wrong magic, or a file shorter than the header or larger than 9,696 bytes |
| `packet_binding_or_sequence_mismatch` | Any other header field, the size of the rows or the payload hash is wrong |
| `noncanonical_pad`, `noncanonical_applied_pad` | A byte that must be zero is not |
| `sync_facts_invalid` | A sync record breaks a limit below |
| `capsule_coordinate_mismatch` | The first frame after a capsule is not at `sourceBoundary + 1` in `inputSegment` |
| `capsule_proof_mismatch` | The first sync record is not the one in the paired start |

## Sync record

48 bytes, little endian. This channel, the players' events, replay capsules and paired starts use the same record. Its encoding is
`pbd-sync-facts-v1` and its definition `pbd-peer-sync-v3`.

| Offset | Size | Field | Meaning and limits |
| ---: | ---: | --- | --- |
| 0 | 4 | boundary | Completed frames of the players' process. At most 4294967294, growing with every record. |
| 4 | 4 | segment | Menu or fight segment of the session, at most 255 |
| 8 | 4 | frame counter | The game's own frame counter |
| 12 | 4 | scene | The game's scene, at most 32 |
| 16 | 4 | hash mask | Which of the three hashes count, at most 7 |
| 20 | 4 | exit gate | 1 while a loading screen is held for both players, otherwise 0 |
| 24 | 8 | hash 0 | Both fighters |
| 32 | 8 | hash 1 | The other battle state and the random generators |
| 40 | 8 | hash 2 | The input history |

The boundary may jump by up to 32,768 where the players' game had frames without input. The spectator runs those as its own load steps. A
larger jump, or another scene than the record's, is `native_scene_or_boundary_mismatch`.

While the game plays, its own state is compared with each record:

| Difference | Result |
| --- | --- |
| Boundary, segment, frame counter, scene or hash mask | `native_coordinate_mismatch` |
| A counted hash | Written to the log once. The game plays on. |
| The word the game used, with applied words | `source_applied_input_mismatch` |
| The word read back from the game | `two_pad_readback_mismatch` |

`PBD_REPLAY_EXACT=1` refuses every hash difference. Only a diagnostic build reads it.

## Controls

`spectator-control-<N>.json` has schema `pbd-spectator-control-1`, the session's `generation` and `bindingDigest`, `serial` (`N`, at most
131,072) and `type`. A file with another identity or number is `control_binding_mismatch`. An unknown type is `unknown_control`.

| Type | Fields | Meaning |
| --- | --- | --- |
| `begin_game` | below | The next game. Accepted only when the game before it has ended. |
| `game_witness` | `gameNumber`, `nativeRound`, `throwBreakLookahead` | The first round call of a game that is streamed from its character select. |
| `end_game` | `gameNumber`, `finalFrame` | The number of frames of the running game, at most 65,536. |
| `game_picks` | `gameNumber` and the three picks | The picks the players agreed. They must be the ones the game loaded. |
| `waiting` | `gameNumber` 1 to 19, `phase` `between_games` or `next_game` | The players are between games. Moves the input deadline. |
| `presentation` | below | What the spectator's window shows. |
| `chat` | `visible`, `additions` | Chat lines for the corner of the picture. |
| `watch_ui` | below | The spectator's own controls, chat panel and names. |
| `stop` | none | The spectator leaves. |

`begin_game`:

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `gameNumber` | 1 to 19 | The capsule's game, or the next one. The same number again after a draw. |
| `kind` | text | `capsule_start`, `clean_character_select` (first game) or `natural_vs` (every later game). |
| `originBoundary` | 0 to 4294967294 | Where the game's stream begins. 0 for a first game without a capsule, `gameOrigin` for a capsule. |
| `originCounter` | 32 bits | The frame counter there. First game without a capsule: `0x80000000` with the low 24 bits of the seed. |
| `stageId`, `leftCharacterRow`, `rightCharacterRow` | three numbers, or all absent | Required, and equal to the session's, in a set with fixed picks. |
| `roundsPerGame` | 3 | Fixed. |
| `nativeRound` | object, optional | `encoding` `pbd-native-round-start-v1`, `pendingPhase` 4, `roundOrdinal` 0 to 8, two 16-bit `randomWords`. |
| `roundWitnessRequired` | true, optional | The stream begins in the character select; a `game_witness` follows. Needs applied words. |
| `load` | object, optional | A rematch that loads directly. Required for every game after the first one that had it. |
| `capsuleRematchEpoch` | 0 to 2^53 - 2, optional | Capsule start only: rematches played before this game. It counts on from one linked set to the next. |
| `throwBreakLookahead` | object, optional | The throw-break rule of this game. A capsule must name the same. |
| `rankScreens`, `rankProfiles` | objects, optional | Ranks to draw. An unreadable value draws none. |

Its refusals are `game_control_unverified`, `native_round_control_invalid`, `native_round_contract_changed`,
`spectator_capsule_identity_mismatch`, `throw_break_rule_retired`, `capsule_rematch_epoch_invalid`, `capsule_rematch_load_unexpected`,
`rematch_load_missing`, `rematch_options_unverified`, `rematch_tail_unverified`, `rematch_load_changed` and `rematch_picks_changed`.

A drawn game is played again under its own number. The next `begin_game` must then hold `load`; anything else ends the spectate with
`draw_replay`, which is no error.

A game whose input was all played and whose score cannot then be read ends without an outcome in the report. The watch goes on: the next
`begin_game` may name the same game, which replays a draw, or the next one.

### What the spectator sees

Text on the screen never ends a spectate. A name, score, preview, turn, notice or part of the chat that cannot be shown is left out. The log
names the first one of a spectate. A control whose own form is wrong is refused with `presentation_invalid`, `watch_ui_invalid` or
`waiting_invalid`; in `watch_ui` that means the revision, the switches and the counts.

`presentation`:

| Field | Value | Meaning |
| --- | --- | --- |
| `mode` | `watch`, `broadcast` or `analyze` | A broadcast shows no chat; analyze adds input histories. |
| `hidden`, `catchUp` | true or false | The cover is up; the game runs faster than live to reach the players. |
| `delayFrames` | 0 to 3600 | How far behind the players the picture is. |
| `leftName`, `rightName` | text | The players. The first 16 bytes show. |
| `score` | `left` and `right`, 0 to 10 | Games won. |

`chat` holds at most 20 `additions`, the messages of the [set channel](set-channel.md#commands).

`watch_ui`:

| Field | Value | Meaning |
| --- | --- | --- |
| `revision` | number that grows | A repeated or lower one is refused. |
| `bar` | true or false | The button bar is shown. |
| `scoreStrip` | true or false, optional | Names, wins and set length over the picture. |
| `firstTo` | 0 to 10 | Set length. |
| `unread` | 0 to 99 | Unread chat lines, on the Chat button. |
| `preview` | `id` 1 to 64, `author` 0 to 16, `text` 1 to 160 bytes | The newest chat line. Shown for six seconds, then faded for one. |
| `turn`, `notice` | `id` and `text` as above | It is the spectator's turn to play; a message to the spectator. |
| `chat` | `tabs` (at most 4 of 1 to 16 bytes), `tab`, `to`, `lines` (at most 8) | The open chat panel. |
| `cards` | `left`, `right`: `language`, `region` | The launcher still sends the players' countries. Nothing reads them. |

The bar shows the pad's own symbols. With the chat closed it holds Stop Watching (Circle), Chat (Square) and HUD (D-pad up). With the chat open
it holds End Chat (Circle) and, with several tabs, Tab (L1 and R1). A broadcast has no bar.

HUD changes which of the spectator's layers are drawn: all, names and score only, controls only, or none. The launcher is not told of the
press. The game's own display is never touched.

## The spectator's controller

The spectator's controllers and the mouse work the screen. They never reach the game that is played. They count only while the game window has
the focus and no in-game menu is open.

`spectator-pad-<N>.json` has schema `pbd-spectator-pad-1`. A press that cannot be written is dropped.

| Field | Value | Meaning |
| --- | --- | --- |
| `generation`, `bindingDigest` | as in the session | |
| `serial` | 1 to 65536 | `N` of the file name |
| `button` | `circle`, `start`, `square`, `triangle`, `l1`, `r1` or `cross` | The button that went down |
| `chatOpen` | true or false | The chat panel was open |
| `shown` | true or false | The spectator's screen was visible. While it is not, only Circle and Start are sent. |
| `uiRevision` | number | The newest `watch_ui` read, 0 before the first |
| `turn` | text, optional | The `id` of the turn on the screen. Cross is sent only while there is one. |

## Reports

`spectator-native-<N>.json` has schema `pbd-spectator-consumer-2`. A file is at most 4,096 bytes and a session writes at most 131,072.
Every report has `bindingDigest`, `generation`, `nativeGeneration`, `gameNumber`, `serial` and `type`.

| Type | `proof` | Meaning |
| --- | --- | --- |
| `prepared` | `clean-cs-owner-v1` or `capsule-clean-owner-v1` | The start state is verified; input may be sent |
| `capsule_initialized` | `native-capsule-owner-v1` | The capsule's game was built |
| `received` | none | A packet passed every check |
| `ready` | `applied-intro-v1` | The fight's first screen shows the right fighters and stage |
| `consumed` | `two-pad-post-v1` | The last frame of a packet was played |
| `ended` | `natural-match-end-v1` | The game ended by itself |
| `stopped` | none | The spectate ended without an error, for example `window_closed` |
| `refused` | none | The spectate ended with an error |

| Type | Further fields |
| --- | --- |
| `prepared` | `owner`, `cia`, `origin`, `through`, the three SHA-256, `seed`, `counter`, `titleId`, `scene`, `subscene` |
| `capsule_initialized` | `capsuleGameNumber`, `sourceBoundary`, `sourceSegment`, `nativeBoundary` |
| `received` | `chunkSerial`, `chunkDigest`, `through`, `frameCount` |
| `ready` | `owner`, `cia`, `origin`, `through`, `introBoundary`, `introFrame`, `stageId`, the two rows, `roundsPerGame`, `nativeRound` |
| `consumed` | `owner`, `cia`, `chunkSerial`, `chunkDigest`, `through`, `boundaryThrough`, `hashCheckedThrough` |
| `ended` | `through`, `boundaryThrough`, `hashCheckedThrough`, and `outcome` `draw` after a draw |
| `stopped`, `refused` | `reason`, `through` |

`through` counts the frames of the game received or played so far. A report that cannot be written is tried again for 60 seconds, with the ones behind it waiting in order; then it is
`report_publish_failed`. When the session
ends for a reason outside this channel, the last report is `refused` with the reason that `session-ended.json` names.

## Waiting and catching up

| Situation | Result |
| --- | --- |
| No input for 60 seconds | `spectator_buffer_timeout` |
| The same, 60 seconds after the last `waiting` control for the awaited game | `spectator_source_stalled` |

Missing input is waited for. It is never replaced by a neutral pad, so the launcher repeats `waiting` for as long as the players are between
games.

To catch up, the emulator raises the vblank rate to 960 Hz and removes its frame limit. It does so only in the character select and the
fight, never in a load. It draws one frame for each live frame, none under the cover, and mutes the sound. Every frame is still played, so
the result is the same.

## Held game

`PBD_SPECTATOR_STANDBY=1` with a channel and without `PBD_MATCH_SEED` starts a game before there is a set. It stops at the clean character
select and waits for the session file.

| File | Schema | Fields |
| --- | --- | --- |
| `spectator-standby.json` | `pbd-spectator-standby-1` | `type` `ready`, `nativeGeneration`, `owner`, `origin`, scene, the three SHA-256, `inputPolicy` |
| `spectator-standby-end.json` | `pbd-spectator-standby-1` | `type` `ended`, `reason`, `waitedMs` |
| `watch-view.json` | `pbd-watch-view-1` | `view`: `full`, `overlay`, `controls` or `clean`. Written by the launcher before the session file. |

The `inputPolicy` of a held game names `sessionStartSkip`, `exitGate`, `keyedDraws`, `battleClockVersion` and `menuHashMask`. A session that
does not fit the held game ends it, with the reason in `spectator-standby-end.json`.

## What the emulator requires

Spectating needs the session, its start skip, exit gate, round lifecycle, tick checkpoints and battle clock version 2. It cannot be combined with
a set of the player's own, a peer, a correction, Practice or a replay: `spectator_mode_conflict`. The emulator, checkpoint and
recipe hashes must be the ones this process runs.

`rpcs3 --pbd-features` prints which optional parts of this page a build knows (`rpcs3/Emu/PBD/core/game/pbd_features.h`):
`watch-fast-forward-1`, `watch-turn-1`, `watch-turn-confirm-1` and `watch-view-1`.

## What a player publishes

With `publishConfirmedInputs` in its [set channel](set-channel.md), a player's game writes `confirmed_inputs` events. They hold
only frames that can no longer be corrected. One event holds at most 15 frames.

| Field | Encoding | Bytes for one frame | Meaning |
| --- | --- | ---: | --- |
| `gameNumber`, `side`, `firstFrame`, `frameCount` | numbers; `left` or `right` | | Which frames, and whose event |
| `data`, `digest` | `pbd-pad-v1` | 8 | This player's pad |
| `pairedData` | `pbd-paired-pad-v1` | 16 | Both players' pads |
| `appliedData` | `pbd-applied-pad-v1` | 16 | The words the game used, of both sides |
| `syncFacts` | `pbd-sync-facts-v1` | 48 | The [sync record](#sync-record) |

Each `data` is base64url without padding and each `digest` is the SHA-256 of its bytes. `pairedData`, `appliedData` and `syncFacts` are
objects with `encoding`, `data` and `digest`; `syncFacts` also names its `definition`.

With `PBD_SPECTATOR_FROM_START=1` the frames begin at the character select. A `game_preparing` event then gives the start before the
picks are known, and `game_started` completes it.

## Tests

`rpcs3/tests/pbd/`: `spectator_channel_test.cpp`, `spectator_start_test.cpp`, `spectator_set_test.cpp`, `spectator_view_test.cpp`,
`spectator_packet_test.cpp`, `spectator_packet_random_test.cpp`, `spectator_ui_test.cpp` and `spectator_standby_test.cpp`.
