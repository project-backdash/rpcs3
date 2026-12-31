# Launcher menus drawn by the game

The launcher shows its menus inside the game's picture: the panel between two games, a found opponent, the running search. It writes small text
files into the folder that `PBD_MENU_CHANNEL` names. The game draws them and answers with a file of its own. The launcher belongs to another
repository.

| File | Writer | Meaning |
| --- | --- | --- |
| `menu.pbd` | launcher, replaced as often as needed | The panel on screen, `PBD-MENU-1` |
| `event-<generation>-<serial>.pbd` | emulator | The player's answer, `PBD-EVENT-1` |
| `search.pbd` | launcher, replaced as often as needed | The search line, `PBD-SEARCH-1` |

Use an existing folder with an absolute path. The game polls `menu.pbd` every 8 ms and, during Practice, `search.pbd` every 250 ms.
It rechecks even an unchanged timestamp. Invalid files leave the previous display in place. Repeated errors need
not produce another log entry. During automatic selection a competing panel waits until selection releases the controls.

Source: `rpcs3/Emu/PBD/core/display/pbd_game_overlay_parser.cpp`, `pbd_game_overlay.cpp` and
`rpcs3/Emu/PBD/core/match/pbd_search_badge.cpp`.

## Practice failures

Before closing a broken fight, the game atomically replaces `<PBD_MENU_CHANNEL>/practice-ended.json` in the same run
folder as `practice-start.json` and `practice-start-result.json`. The entire record is
`{"schema":"pbd-practice-ended-1","reason":"stage_load_failed"}`.

| Reason | When the game writes it |
| --- | --- |
| `stage_load_failed` | The requested fight was invalid or timed out. |
| `stage_load_partial` | A stage request failed after it started loading resources. |
| `reset_failed` | The game's reset started but did not finish safely. |

Exit Practice, a launcher stop, a portrait and a refused opening write no such file. A failed write only logs.
The launcher can use the marker to keep a search running even when the process exits successfully.

## Common rules for the panel, answers and search line

- The first line is the name of the format. Every other line is `key=value`. Empty lines are allowed.
- Parts of a value are separated by `|`. Texts are UTF-8. A control character, `|` or `%` inside a text is written as `%` and two hex digits, but
  a decoded text must not contain control characters either.
- Unknown keys and out-of-range values invalidate the file. Only `row`, `game` and `base` may repeat in a menu.
- `generation` grows with every new content. A file with the same or an older generation is ignored.
- Lengths are bytes after decoding.

## `PBD-MENU-1`

At most 16,384 bytes. `generation` and `visible` are required.

| Key | Value | Meaning and limits |
| --- | --- | --- |
| `generation` | from 1 | |
| `visible` | 0 or 1 | A visible panel needs a title |
| `kind` | see below | Which panel it is. Without it: `menu`. |
| `command` | from 1 | The number of the [set command](set-channel.md#commands) whose effect this panel shows |
| `title`, `subtitle` | up to 80 and 256 bytes | |
| `confirm`, `back` | up to 40 bytes each | Words beside the two buttons. Without them: `Choose` and `Back`. |
| `close` | 0 or 1 | 1, the default: the panel closes when the player answers |
| `row` | `<0 or 1>\|<label>\|<note>` and optional `\|<help>` | Up to 8. 0: cannot be chosen. Label 1 to 80, note up to 120, help up to 160 bytes. |
| `selected` | row number from 0 | The row that is marked first |
| `chosen` | row number from 0 | The row this player already took. That row must be one that cannot be chosen. |
| `timer` | `<deadline>\|<length>\|<title>\|<detail>\|<0 or 1>` | Deadline in Unix milliseconds, length 1 to 600,000 ms, title 1 to 40, detail up to 64 |
| `countdown_row` | row number from 0 | The row that shows the countdown. Needs `timer`. |
| `status` | up to 160 bytes | A line of state |
| `dialog` | `<message>\|<detail>` | A question over the panel, 1 to 80 and up to 200 bytes. The rows are its answers. |
| `base` | `<0 or 1>\|<label>\|<note>` | Up to 8 rows of the panel under a `dialog`. Drawn only. |
| `score` | `<first to>\|<games>\|<left>\|<right>` | First to 1 to 10, one `L` or `R` for every decided game, two names of 1 to 48 bytes |
| `fighters` | `<left>\|<right>` | Up to 32 bytes each. Needs `score`. |
| `next` | `<left>\|<right>` | The next players, up to 48 bytes each. Needs `score`. |
| `you` | `L` or `R` | This player's side. Needs `score`. |
| `game` | `<number>\|<L, R or D>\|<rounds>\|<rounds>\|<stage>` | Up to 24, in order. Winner's rounds first. `D` is a draw. Stage up to 40 bytes. |
| `rank` | `<up, down, attained or same>\|<rank>\|<rating>\|<change>` | Rank 0 to 34, rating 0 to 99999, change -9999 to 9999 |
| `placing` | `<before>\|<after>\|<total>` | Sets towards the first rank. Total 1 to 10, at most one set between the first two. |
| `rival` | 1 to 80 bytes | What the other player is doing |
| `link` | `<0 to 4>\|<words>` | Signal bars and 1 to 48 bytes |
| `opponent` | `<plate>\|<rating or ->` | The other player's new standing |
| `card` | `<fighter>\|<name>\|<plate>` | A challenger: up to 24 ASCII characters, 1 to 48 bytes |
| `ping` | `<1 to 4>\|<ms>` | Bars and round trip, up to 9,999 ms |
| `pill` | `placement` | Marks a challenger who has no rank yet |

A plate is `r0` to `r34` for a rank, `p<done>/<total>` for a player without one (total 1 to 10), or `-` for none.

Some keys belong to certain panels only. The file is refused when they stand in another one:

| Key | Needs |
| --- | --- |
| `placing` | `kind=post_set` and `you` |
| `opponent` | `kind=post_set`, `score`, `you` and a plate. A rank plate has a rating of 0 to 99999, a placement plate has `-`. |
| `link` | `kind=post_set` |
| `rival` | `you`, or `kind=challenger` |
| `card`, `ping`, `pill` | `kind=challenger` |
| `game` | `score`. The decided games must match its letters, and a draw repeats its number. |

| `kind` | Used for |
| --- | --- |
| `menu`, `drawer`, `text` | General panels |
| `prompt` | A question, such as a found match |
| `challenger` | A new challenger with a card |
| `post_set` | The panel after a set, for `show_post_set` |
| `choice_rejected` | A choice that the lobby refused, for `choice_rejected` |
| `set_ended` | The end, for `end_set`. This one is written with `visible=0`. |

### Panels and set commands

`show_post_set`, `choice_rejected` and `end_set` of the [set channel](set-channel.md) take effect with their panel. The panel names the command
in `command`, has the matching kind and a newer generation than the one before. The first two are visible and have `close=0`. It does not matter
which of the two files arrives first.

### Controller

- A visible panel takes this player's controller from the game. The game sees no buttons until all of them were released after the panel.
- Up and Down move the mark over the rows that can be chosen. Cross answers `confirm`, Circle answers `back`.
- A new file with the same rows keeps the player's mark, unless it moves `selected`.
- During Practice, only a prompt or challenger panel with a countdown of the lengths used for a found match is shown.
- Between two games of a set, Left and Right choose this player's input delay for the next game, unless the set locks it.

## `PBD-EVENT-1`

```text
PBD-EVENT-1
generation=<that of the panel>
serial=<from 1, grows with every answer>
action=<confirm or back>
selected=<row number>
```

The emulator writes the whole file and moves it into place. A file that exists is never replaced; the emulator then takes the next serial, up to
four times.

## `PBD-SEARCH-1`

At most 256 bytes. A line under the life bars during Practice that shows how long a search has been running.

| Key | Value | Meaning and limits |
| --- | --- | --- |
| `generation` | from 1 | Required |
| `active` | 0 or 1 | Required |
| `mode` | `quick` or `ranked` | Required while a search runs, forbidden otherwise |
| `started` | Unix milliseconds | As `mode` |
| `placing` | `<done>\|<total>` | Only for a running Ranked search. Total 1 to 10. |

## `pbd-navigate-1`

```json
{"schema":"pbd-navigate-1","target":"launcher"}
```

The emulator publishes a complete request at `PBD_NAVIGATE_REQUEST` when the player chooses a destination in Settings.

| `target` | Row | Requested action |
| --- | --- | --- |
| `launcher` | Return to Launcher | Open the main menu |
| `quit` | Exit Game | Close the launcher |

Without the switch the menu has neither row.

Source: `rpcs3/Emu/PBD/core/display/pbd_settings_launcher.cpp`.

## Pictures

| Setting | Content | Limits |
| --- | --- | --- |
| `PBD_RANK_BADGES` | Folder with `rank_00.png` to `rank_34.png` | PNG, up to 2 MiB each |
| `PBD_RANK_NAMES` | Names of the ranks in order, separated by `\|` | Up to 37 names of 1 to 24 printable ASCII characters. One wrong name discards all. |
| `PBD_NOTICE_ART` | Folder with the pictures of the notices | PNG, up to 4 MiB each. `version.txt` must hold `pbd-notice-art-2`. |

The folders are absolute paths. A missing one is looked for again when a new panel or a
`vs_cards` command arrives, at most every ten seconds. Without a badge the plate shows the name of the rank, and without a name no words.

## Tests

`rpcs3/tests/pbd/`: `game_overlay_test.cpp`, `search_badge_test.cpp` and `set_notices_test.cpp`.
