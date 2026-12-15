# Lobby presentation at shared boundaries

## Ranked notices

Source: `rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_lobby.cpp`.

The Ranked notices (pbd::set_notices) for this fresh boundary: the manifest's names, ranks, game and score, the launcher's
mode, captions, stakes and placement counts, the stake words this game writes, and the game's screen (the scene and, in a
fight, the pending phase word the recorder classifies, which also names whose intro plays). In a fight it
also reads whether the game draws each plate, and at a knockout each side's change word (pbd::game_profile::change_address),
which the game sets where it flips that side's plate. Display only: reads of guest memory, never a write, and only where no
re-execution runs. The game's first VS frame lifts the loading cover, so the stock VS screen shows
(publish_game_overlay).

## Player records

Source: `rpcs3/Emu/PBD/emulator/match/pbd_session_profiles.cpp`.

A lobby set's players (lobby, Quick Match and Ranked alike) in the game's records, from the set's manifest, which both PCs hold
alike. Called only where both PCs stand on the same boundary with nothing before it left to re-execute (the session start and
each scene change's barrier, `segment`), so both games hold the same bytes from the same frame on; the records are display
only and outside the hashed regions, so neither rollback nor the sync check depends on them. The PLAYER DATA numbers are those
both PCs agree on (agreed_game_records), written only where they may change (pbd::game_profile::records_may_change). Without
a lobby channel, profile and record writes are skipped unless `friend_plates` was loaded from `PBD_PLAYER_PLATES`.
That explicit route writes the displayed friend names/ranks and clears both win/loss records; peer play resolves
its displayed ranks from the shared record announcement. Ordinary Practice and stock modes without friend plates
skip these profile/record writes. Custom-look writes run before this branch and have their own conditions.
As a fight's first screen begins, the log says whether the game draws each lobby plate and what the PLAYER DATA bars show.
