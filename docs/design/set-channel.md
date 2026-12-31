# The set channel

`PBD_SET_CHANNEL` names the set folder. The launcher supplies the manifest and commands.
The emulator publishes events. Network path commands use a separate series.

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
- Publish each numbered file by moving a complete temporary file into place. Never replace an existing serial.
- A file is at most 262,144 bytes and 8,192 JSON values. A `game_started` event with a game-start capsule may hold 32,768 values.
- A name that appears twice in one object refuses the file.
- An identifier is 1 to 64 visible ASCII characters without spaces. Other text has no control characters. Lengths count bytes of UTF-8.
- A missing or temporarily inaccessible command is retried. A malformed command can wait for the game's result
  before the emulator reports `invalid_command` in `contract_error`.
- Correctly addressed display and stream commands with unusable content can be skipped and acknowledged.
  Invalid optional fields are ignored. The emulator logs the first group of bad fields separately for records and other display data.
- The writer retries a blocked serial in order for as long as it lives. A final flush waits up to 250 ms.
  A failed flush leaves the queue intact. Process exit loses any bytes still unwritten.
  Spectator data can be replaced or dropped without stopping the fight.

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
| `vs_cards` | Any time | `visible`, optional `mode` and optional `character` inside each side |
| `rank_stakes` | Any time | `left` and `right`, below |

- `continue_game` may only come after the result of the last game. It names the next game and the score the last one made. After a draw it
  carries `"replay":"draw"` with the same number and score.
- With in-game picks, a non-draw continuation can set `stage` to `random`. Invalid random requests give `bad_random_stage`.
  Repeated member IDs, fighter picks, stage and checked rules must match the set (`changed_set_values`).
- `next_set` gives the set another `nextSetId` and `matchId`. The players may get a new `rank`, `ranks`, `record` or `records`. A player without
  one keeps the old values, with the games of the finished set added to the record.
- `allowedActions` has 1 to 8 different entries: `rematch_same`, `leave_seat`, `watch`, `leave_queue`, `join_battle`, and for the loser also
  `random_other` and `change_fighter`.
- A chat message has `messageId`, and optionally `text` (up to 1,120 bytes) and `authorName` (up to 16 bytes). One that cannot be shown is left
  out. The emulator ignores `at`.
- `stream_status` stops or resumes `confirmed_inputs` only. It never touches the game.
- `vs_cards` accepts `ranked` or `quick` for `mode` and 1–24 printable ASCII bytes for `character`. It ignores language and region.

The emulator reports `command_applied` as follows.

| Command | Acknowledged |
| --- | --- |
| `continue_game`, `next_set` | During application after the previous result is sealed and the command passes the set checks |
| `show_post_set`, `choice_rejected` | With the matching visible [panel](launcher-menus.md). Before a result, acknowledged and skipped |
| `end_set` | With the matching hidden `set_ended` panel |
| `end_set` while the two games wait for each other | At once, because nothing can be drawn there. The session ends as `lobby_set_ended`. |
| Display and stream commands | After handling or skipping the command. An acknowledgment can be retried |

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

A malformed `load` or a continuation with both `load` and `stage` gives `bad_rematch_load`.
A valid record can still fail the check against the sealed game (`rematch_load_refused`).
A direct start requires a load for every further game.

## The states of a set

The game's side of a set (`lobby_set::driver`) is in one of these states:

| State | Left for | When |
| --- | --- | --- |
| Not begun | Before the fight | The set starts at its first boundary |
| Before the fight | Fighting | `game_started` at the round intro. With `any_intro`, a character intro or an already running fight also qualifies |
| Fighting | Game decided | The local game confirms the outcome and captures the rematch state (`game_result`) |
| Game decided, set open | Before the fight | `continue_game`: the next game, or the replay of a draw |
| Set decided | Before the fight | `next_set`: game 1 of another set |

The fight can run while the start waits for output. The emulator holds a verified ending locally until
both the result and its following event are on disk. The next game still requires the launcher's matching
command. Neither a blocked serial nor a local seal establishes agreement between the players.
A refusal during a fight can also wait for confirmed play to leave battle before reporting `contract_error`.

Each game has its own [spectator stream](spectator-wire.md). Losing the stream leaves the match running.

## Events

Every event carries `schema`, `sessionId`, `setId`, `serial`, `at` (UTC, with milliseconds) and `type`.

| `type` | Written | Fields |
| --- | --- | --- |
| `game_preparing` | When a game may be watched from its select on | `gameNumber`, `cleanStart`, `start` |
| `game_started` | At the first round | `gameNumber`, `stageId`, both character rows, `cleanStart`, `start`; optional `gameStartCapsule` |
| `confirmed_inputs` | Up to 15 frames per event while streaming | This player's inputs, see [spectator-wire.md](spectator-wire.md) |
| `game_result` | At the local result above | The picks, `winner`, `roundWins`, `finalFrame`, `rematchState`; optional `performance` |
| `between_games_ready` | After a result that does not decide the set | `gameNumber` |
| `set_ended` | After a result that decides the set | `winner`, `score`, `reason` `completed` |
| `command_applied` | After each command | `commandSerial` |
| `leave` | When this player gives up | `action` `leave_seat` with `cause`, or `peer_wait` |
| `contract_error` | When the set cannot go on; for a refusal in a running fight, once that fight is left | `code`, and `detail` of up to 1,024 bytes |

- The character rows are `leftCharacterRow` and `rightCharacterRow`. A fixed set reports the agreed ones; anything else the game did refuses the
  set. A set with in-game picks reports what the players took, and the result must repeat it.
- A draw has `winner` null and `outcome` `draw`. Both fighters then have three rounds.
- For a watched peer, `leave_seat` requires a valid packet less than a second old and no observed peer end.
  Unwatched peers skip this check. Causes are `start_select`, `stop_request` and `window_closed`.
- `performance` (`pbd-fight-timing-1`) has `fightFrames` and `onTimeFrames`.
- The record of the set's results can refuse what the game shows during a fight. The set then publishes no result, successor or
  `leave`, but the fight is played to its end under rollback. `contract_error` is written, and the session ends as
  `lobby_lifecycle_refused` when confirmed updates leave battle or the session ends earlier.
- The names of all `contract_error` codes stand at the calls of `refuse` in `pbd_lobby_set_driver.h` and `.cpp` and under `emulator/`. Why a command
  could not be read, such as `changed_set_values`, is in the log only.
- What the player chooses after a set goes through the menu files, not through an event.

## Ranked stakes

`rank_stakes` says what a won and a lost set do to each player. It is display only and never changes the result.

| Field in `left` and `right` | Value | Meaning |
| --- | --- | --- |
| `win`, `loss` | `none`, `promote`, `demote` or `place` | What happens to the rank |
| `winRank`, `lossRank` | 0 to 34 | The rank after it |
| `placement` | Optional. `total` 1–10, `done` 0 through `total` | Sets played towards the first rank |
| `record` | `wins`, `losses`, optional | As in the manifest |

Each command replaces the last one. `next_set` clears it.

With `PBD_RANK_SCREENS=1` the game shows its own promotion banners, life-bar marks and rank-up screen from these values:

- At a scene barrier the peers exchange `rank_stakes` in the [input message](native-network-recovery.md#packets).
  They use matching values only.
- The values of a game are fixed when its `continue_game` is applied. The first game of a set has none.
- They are recorded as `start.rankScreens` and in the replay as `capsule.rankScreens`: `stakeLeft` and `stakeRight` 0 to 2, `promoteLeft` and
  `promoteRight` -1 to 34. Watchers and replays show the same screens from them.
- The wins and losses under the life bars, and ranks from a `ranks` table, are compared in the same way. When the two games hold different
  numbers, both show zeros and rank 0.

## Tests

Use the [native test commands](../../BUILDING.md#tests) with `--gtest_filter=PbdSetCommand.*:PbdLobbySetDriver.*`.
[Command tests](../../rpcs3/tests/pbd/set_command_test.cpp) cover rejected input.
[Driver tests](../../rpcs3/tests/pbd/lobby_set_driver_test.cpp) follow confirmed rounds and events.
