# The set channel

The launcher and a player's game run a set through a folder of small JSON files. `PBD_SET_CHANNEL` names the folder. The launcher says what the
set is and what comes next. The game says what was played. The launcher belongs to another repository.

| File | Writer | Meaning |
| --- | --- | --- |
| `set-session.json` | launcher, once, before the set | The manifest: players, rules and score |
| `set-command-<serial>.json` | launcher | What to do next |
| `set-event-<serial>.json` | emulator | What happened |
| `network-path-<serial>.json` | launcher | Another network path, see [native-network-recovery.md](native-network-recovery.md) |

Source: `pbd_set_manifest.h`, `pbd_set_commands.h`, `pbd_set_event_payload.h`, `pbd_set_channel.h` and
`pbd_lobby_set_driver.h`, all in `rpcs3/Emu/PBD/core/match/`. `core/util/pbd_numbered_files.h` reads and writes the numbered files here
and in the [spectator channel](spectator-wire.md).

## Rules for every file

- Serials count from 1, separately for commands and events. The emulator looks for the next command only, every 8 ms.
- A file is written under another name and moved into place, so nobody reads half a file. A written file never changes.
- A file is at most 262,144 bytes and 8,192 JSON values. A `game_started` event with a game-start capsule may hold 32,768 values.
- A name that appears twice in one object refuses the file.
- An identifier is 1 to 64 visible ASCII characters without spaces. Other text has no control characters. Lengths count bytes of UTF-8.
- A command that cannot be read or breaks a rule ends the set: the event `contract_error` with the code `invalid_command`, then the end of the
  session. While a game is still to be played to its result, it waits, and the set ends once that result is confirmed.
- A `show_post_set` or `choice_rejected` that comes before the result is acknowledged and does nothing.
- Fields marked "display only" are the exception. A wrong one counts as left out and is named once in the log.
- An event that cannot be written is tried again for 60 seconds while the game plays on, the ones behind it waiting in order. After that, the
  emulator writes no further ones and the session ends.

## Manifest

A manifest that cannot be read or breaks a rule ends the start with `lobby_manifest_invalid`. No event is written. The log names the reason, such as
`bad_rules`, but not the field.

`set-session.json`. Schema `pbd-set-contract-1` agrees fighters and stage beforehand. Schema `pbd-set-contract-2` adds `selection`. Commands and
events carry the schema of their manifest.

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `schema` | text | One of the two names above |
| `sessionId`, `setId`, `matchId` | identifier | Repeated by commands and events, except `matchId` |
| `localMemberId`, `localSide` | identifier, `left` or `right` | This player. Must be the member on that side. |
| `left`, `right` | object | The two players, below. Two different members. |
| `selection` | object | Schema 2 only. `mode` is `fixed` or `in_game`. |
| `selection.characterSeconds`, `selection.stageSeconds` | 5 to 99 | With `in_game`: the countdowns of the game's own select |
| `stage` | object | Fixed: `rule` `fixed` and `id`, 0 to 37. In game: `rule` `in_game`, `picker` `right`, and no `id`. |
| `rules.firstToGames` | 1 to 10 | Games to win |
| `rules.roundsPerGame` | 3 | Rounds to win one game |
| `rules.allowJinpachi` | true or false, optional | Without it, character rows from 81 up are refused |
| `score.left`, `score.right` | 0 to `firstToGames` - 1 | Games won so far |
| `gameNumber` | 1 to 19 | Must be the sum of the score plus 1 |
| `build`, `compat` | text | Must equal the emulator's own values |
| `spectator.publishConfirmedInputs` | true or false | Whether this game writes `confirmed_inputs` |
| `spectator.encoding` | `pbd-pad-v1` | |
| `rankProfiles` | true or false, optional | Adds the ranks of both players to `start`, see [spectator-wire.md](spectator-wire.md) |

One player, `left` or `right`:

| Field | Value | Meaning and limits |
| --- | --- | --- |
| `memberId` | identifier | |
| `name` | 1 to 16 bytes | Letters, digits, space, `_`, `.` and `-` |
| `character` | object or null | Fixed: `id` of 1 to 64 lower-case letters, digits or `_`, and `row`, 0 to 84. In game: null or left out. |
| `rank` | 0 to 36, optional | The rank shown |
| `ranks` | list, optional, display only | Up to 64 groups `{"rows":[...],"rank":0..36}`. Each row 0 to 84 once. |
| `record` | object, optional, display only | Fixed fighter: `wins` and `losses`, 0 to 99999 |
| `records` | list, optional, display only | In-game pick: up to 64 groups `{"rows":[...],"wins":..,"losses":..}` |
| `look` | object, optional | Fixed fighter: a custom costume |
| `lookTable` | text, optional | In-game pick: the player's costumes |

With a `ranks` table the row that is really played decides the rank shown, and a character that is not in the table shows rank 0. A wrong table
counts as empty. [custom-costume-records.md](../custom-costume-records.md) describes the costumes.

## Commands

Every command carries `schema`, `sessionId`, `setId`, `serial` and `type`.

| `type` | Taken | Fields |
| --- | --- | --- |
| `continue_game` | After a game | `gameNumber`, `score`; optional `replay`, `load`, `stage`, `left`, `right`, `rules` |
| `next_set` | After a set, against the same player | `nextSetId`, `matchId`, `gameNumber` 1, `score` 0:0, `rules`; optional `load`, `stage`, `left`, `right` |
| `show_post_set` | After a game's result | `role` `winner` or `loser`, `challengerWaiting`, `allowedActions` |
| `choice_rejected` | After a game's result | `reason`, 1 to 128 bytes |
| `end_set` | Any time | `reason`: `completed`, `left`, `service_lost` or `result_disputed` |
| `chat_overlay` | Any time | `visible`, `additions`: up to 20 messages |
| `stream_status` | Any time | `status`: `active`, `paused_slow`, `suspended` or `ended`; optional `reason` |
| `vs_cards` | Any time | `visible`; `left` and `right` with `language` and `region`; optional `mode` and `character` |
| `rank_stakes` | Any time | `left` and `right`, below |

- `continue_game` may only come after the result of the last game. It names the next game and the score the last one made. After a draw it
  carries `"replay":"draw"` with the same number and score.
- `stage` in `continue_game` may be the text `random` in a set with in-game picks: the stage countdown then starts at zero. Everything else that a
  command repeats from the manifest must be unchanged, otherwise `changed_set_values`.
- `next_set` gives the set another `nextSetId` and `matchId`. The players may get a new `rank`, `ranks`, `record` or `records`. A player without
  one keeps the old values, with the games of the finished set added to the record.
- `allowedActions` has 1 to 8 different entries: `rematch_same`, `leave_seat`, `watch`, `leave_queue`, `join_battle`, and for the loser also
  `random_other` and `change_fighter`.
- A chat message has `messageId`, and optionally `text` (up to 1,120 bytes) and `authorName` (up to 16 bytes). One that cannot be shown is left
  out. The launcher also writes the time, `at`, which nothing reads.
- `stream_status` stops or resumes `confirmed_inputs` only. It never touches the game.
- `vs_cards`: `language` up to 16 bytes, `region` up to 32, `mode` `ranked` or `quick`, `character` 1 to 24 printable ASCII characters. The last
  two are display only.

The emulator answers a command with the event `command_applied` once its effect is there:

| Command | Acknowledged |
| --- | --- |
| `continue_game`, `next_set` | When it is read. The next game then begins at once. |
| `show_post_set`, `choice_rejected`, `end_set` | When the panel that names the same command number is on screen, see [launcher-menus.md](launcher-menus.md) |
| `end_set` while the two games wait for each other | At once, because nothing can be drawn there. The session ends as `lobby_set_ended`. |
| All others | When it is read |

While the game waits for the other player it still takes `chat_overlay`, `vs_cards`, `rank_stakes`, `stream_status` and `end_set`, in order.

### Loading the next game directly

`load` lets `continue_game` and `next_set` skip the select. It repeats what the last result reported in `rematchState`:

| Field | `rematchState` | `load` |
| --- | --- | --- |
| `schema` | `pbd-rematch-state-1` | `pbd-rematch-load-1` |
| Game | `gameNumber` | `previousGame` and `nextGame` |
| `epoch` | A counter, from 0 | The same plus 1. It tells a new load from one already used. |
| `endFrame` | The game's length in frames | The same |
| `selection` | `leftRow`, `rightRow`, `stageId` | The same rows. Another stage only with `randomStage` true. |
| `options` | `roundsPerGame`, `roundTimeIndex` 0 to 4, `handicapPercent` 100 and 100 | The same |
| `randomStage` | | true or false |
| `repick` | | Optional, `left` or `right`: the loser picks a fighter again. Only with in-game picks, never after a draw. |

A field that is missing, unknown or different refuses the command, and so does a `continue_game` with both `load` and `stage`:
`bad_rematch_load`. A set that started without the select needs a `load` for every further game.

## Events

Every event carries `schema`, `sessionId`, `setId`, `serial`, `at` (UTC, with milliseconds) and `type`.

| `type` | Written | Fields |
| --- | --- | --- |
| `game_preparing` | When a game may be watched from its select on | `gameNumber`, `cleanStart`, `start` |
| `game_started` | At the first round | `gameNumber`, `stageId`, both character rows, `cleanStart`, `start`; optional `gameStartCapsule` |
| `confirmed_inputs` | Every 15 frames | This player's inputs, see [spectator-wire.md](spectator-wire.md) |
| `game_result` | When both games agree on the end | The picks, `winner`, `roundWins`, `finalFrame`, `rematchState`; optional `performance` |
| `between_games_ready` | After a result that does not decide the set | `gameNumber` |
| `set_ended` | After a result that decides the set | `winner`, `score`, `reason` `completed` |
| `command_applied` | After each command | `commandSerial` |
| `leave` | When this player gives up | `action` `leave_seat` with `cause`, or `peer_wait` |
| `contract_error` | When the set cannot go on | `code`, and `detail` of up to 1,024 bytes |

- The character rows are `leftCharacterRow` and `rightCharacterRow`. A fixed set reports the agreed ones; anything else the game did refuses the
  set. A set with in-game picks reports what the players took, and the result must repeat it.
- A draw has `winner` null and `outcome` `draw`. Both fighters then have three rounds.
- `leave_seat` is written only while the other game still sends: its last packet is less than a second old. A lost opponent never counts as
  leaving. `cause` is
  `start_select`, `stop_request` or `window_closed`.
- `performance` (`pbd-fight-timing-1`) has `fightFrames` and `onTimeFrames`.
- The names of all `contract_error` codes stand at the calls of `refuse` in `pbd_lobby_set_driver.h` and `.cpp` and under `emulator/`. Why a command
  could not be read, such as `changed_set_values`, is in the log only.
- What the player chooses after a set goes through the menu files, not through an event.

## Ranked stakes

`rank_stakes` says what a won and a lost set do to each player. It is display only and never changes the result.

| Field in `left` and `right` | Value | Meaning |
| --- | --- | --- |
| `win`, `loss` | `none`, `promote`, `demote` or `place` | What happens to the rank |
| `winRank`, `lossRank` | 0 to 34 | The rank after it |
| `placement` | `done` and `total` 1 to 10, optional | Sets played towards the first rank |
| `record` | `wins`, `losses`, optional | As in the manifest |

Each command replaces the last one. `next_set` clears it.

With `PBD_RANK_SCREENS=1` the game shows its own promotion banners, life-bar marks and rank-up screen from these values:

- Both players receive `rank_stakes` from their own launcher, at different times. Each game sends its values with every scene change
  (`rank_stakes` in the [input message](native-network-recovery.md#packets)). A game uses them only when both sent the same.
- The values of a game are fixed when its `continue_game` is applied. The first game of a set has none.
- They are recorded as `start.rankScreens` and in the replay as `capsule.rankScreens`: `stakeLeft` and `stakeRight` 0 to 2, `promoteLeft` and
  `promoteRight` -1 to 34. Watchers and replays show the same screens from them.
- The wins and losses under the life bars, and ranks from a `ranks` table, are compared in the same way. When the two games hold different
  numbers, both show zeros and rank 0.

## Tests

`rpcs3/tests/pbd/`: `set_channel_test.cpp`, `set_records_test.cpp`, `set_command_test.cpp`, `lobby_set_driver_test.cpp`,
`lobby_next_set_test.cpp`, `lobby_rank_screens_test.cpp`, `rematch_test.cpp` and `rematch_json_test.cpp`.
