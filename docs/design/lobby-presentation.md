# Lobby presentation at shared boundaries

A lobby set (lobby, Quick Match and Ranked) shows the launcher's names, ranks and scores in two ways: PBD draws notices over the
picture, and the game's own records are filled so that the game draws the names itself.

## Notices

Source: `publish_set_notices()` in `rpcs3/Emu/PBD/emulator/match/pbd_lobby_session.cpp`; the texts are
composed in `rpcs3/Emu/PBD/core/match/pbd_set_notices.cpp`, and the places are in `pbd_set_notices_layout.h` beside it.

The notices are composed once for each fresh boundary, never in a re-execution. They only read the game's memory. Sources:

| From | What |
|---|---|
| The set's manifest | names, ranks, game number, wins needed, games won, which side this PC plays |
| The launcher's commands | mode of the set, picked fighters, placement counts, stakes |
| The game | scene; in a fight the pending phase, which also says whose intro plays |
| The game, in a fight | whether it draws each player's plate |
| The game, at a knockout | each side's change word (`pbd::game_profile::change_address`), set where the game promotes that side's plate |

The first VS frame of a game lifts the loading cover (`publish_game_overlay()`), so that the game's own VS screen shows.

## Player records

Source: `write_game_profiles()` in `rpcs3/Emu/PBD/emulator/match/pbd_session_profiles.cpp`.

It writes both players' names and ranks from the manifest into the game's records. Both PCs hold the same manifest.

- It runs only at the session start and at the barrier of each scene change. Both PCs stand on the same boundary there and nothing
  before it is left to re-execute, so both games hold the same bytes from the same frame on.
- The records are display only and lie outside the hashed regions. Neither rollback nor the sync check depends on them.
- The numbers of the PLAYER DATA bars are written only where they may change (`pbd::game_profile::records_may_change`). They are the
  numbers both PCs agree on (`agreed_game_records()`); without agreement the bars show zeros.
- As a fight's first screen begins, the log says whether the game draws each plate and what the bars show.

Without a lobby channel nothing is written, unless `PBD_PLAYER_PLATES` named the friends' plates. That route writes the shown names and
ranks and sets both win and loss counts to zero. Two PCs show plates only if both announced the same ones.

Custom costumes are written first, under [conditions of their own](../custom-costume-records.md).
