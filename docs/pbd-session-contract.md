# The session contract

The launcher starts the game and reads its status. See the [frame glossary](../ARCHITECTURE.md#words-for-a-frame)
for the terms used in a session.

| Topic | Page |
| --- | --- |
| Playing a set: manifest, commands and events | [design/set-channel.md](design/set-channel.md) |
| Menus and search line inside the picture | [design/launcher-menus.md](design/launcher-menus.md) |
| Packets between the two games | [design/native-network-recovery.md](design/native-network-recovery.md) |
| Watching a set, and a game held ready to watch | [design/spectator-wire.md](design/spectator-wire.md) |
| Replay files | [design/game-start-capsule.md](design/game-start-capsule.md) |
| Records for finding problems | [diagnostic-records.md](diagnostic-records.md) |
| Every switch in the environment | [environment-controls.md](environment-controls.md) |

## Session policy

`PBD_SESSION_POLICY=direct-v1` selects the rules a player's game runs with. Without it the emulator takes them one by one from the environment,
which is for test runs. Any other value refuses the start with `session_policy_invalid`. The policy is read once and does not change during the
session.

| Rule | Value under `direct-v1` | Named in |
| --- | --- | --- |
| Pages saved every step | 616 pages of 4 KiB, in 135 ranges | `static_ranges` in `core/rollback/pbd_rewind_ranges.h` |
| Bytes a rewind leaves alone in every run | 8 ranges | `write_exclusions` in the same file |
| [Additional restore exclusions](design/rollback-memory.md#memory-a-rewind-leaves-alone) under the direct policy | 34 ranges | `checkpoint_exclusions` in the same file |
| Saved steps | 9 | `ring_size` in `core/session/pbd_session_policy.h` |
| First step that may be corrected | 110 | `roll_begin` in the same file |
| Steps the loading gate waits after both games are ready | 8 | `gate_lag` in the same file |
| Battle clock | version 2 | [design/netcode-restore-clock.md](design/netcode-restore-clock.md) |
| Draws eligible to skip during correction | 4 routines (2 conditional), 10 more during a fight | [design/rollback-memory.md](design/rollback-memory.md) |
| Pictures of repeated steps | never shown | `replay_presentation_of` in `core/session/pbd_session_policy.h` |

All paths start at `rpcs3/Emu/PBD/`.

- `PBD_TICK_PROBE_PAGES`, a page list for test runs, must not be set with this policy: `session_policy_memory_conflict`.
- Switches for the ring size, the gate's steps and the hold time have no effect.
- `PBD_SESSION_STAGE_SYNC=0` turns off the shared random seeds for menus and stages. `PBD_SESSION_EXIT_GATE=0` turns off the loading gate, which
  is on for a set, for a game held ready for one, and with `PBD_PREPARE_FOR=lobby`.
- Seed, player side, ports, input delay and prediction limit are given for each set.
- Decimal recipe settings must be complete unsigned numbers in range.

## Session status files

The emulator writes these files into the folder of the trace that `PBD_UPDATE_TRACE` names. It writes each under another name and moves it into
place.

| File | Written when |
| --- | --- |
| `session-ready.json` | The start state was checked and all parts run |
| `session-failed.json` | The session could not be set up |
| `session-ended.json` | The session ended. Check `rawTraceComplete` and `rawTraceDropped` for missing rows |

All three have the same fields:

| Field | Value | Meaning |
| --- | --- | --- |
| `schema` | `pbd-session-status-1` | |
| `state` | `ready`, `failed` or `ended` | As the file name |
| `nativeGeneration` | number | Tells this game from an earlier one of the same process |
| `reasonCode` | text or null | Why. Null when ready. |
| `guardDetail` | text, optional | Which check refused a bind or start when the launcher needs the general `guard_failed` reason. |
| `checkpointUsable` | true, false or null | Whether the start state was good. Null: it was not looked at. |
| `rawTraceComplete`, `rawTraceDropped` | true or false, number | Whether the input trace has every step, and how many are missing |

- The launcher reads `failed` before `ready`. If neither appears, check the output path and the emulator's exit code.
- Only `checkpointUsable` false says that the start state is damaged. A time limit or a wrong setting says nothing about it.
- `reasonCode` of an ended session is the code of the failed check, or one of the general reasons in `reason_text`
  (`emulator/session/pbd_end_codes.cpp`), such as `user_stopped`, `match_ended`, `lobby_set_ended` or `output_failed`.

`session-peer-stop.json` names the end that came from the connection. The first one written stands.

| Field | Meaning |
| --- | --- |
| `schema` | 1 |
| `reason` | `peer_session_ended`, `peer_silence_timeout`, `peer_recovery_timeout`, or `game_stall_timeout` for this game |
| `peer_role`, `session` | The other side, 0 or 1, and the number in every packet |
| `remote_reason`, `remote_tick` | What the other game sent in its end message, 4294967295 for nothing |
| `last_valid_receive_us` | When the last valid packet came |

`PBD_STOP_FILE` names a file that the launcher creates to ask for the end of the game, also while it is still loading.

## Commands without a game

Each prints one line of JSON and ends.

| Argument | Schema | Answer |
| --- | --- | --- |
| `--pbd-features` | `pbd-features-1` | `features`, below |
| `--pbd-host-info` | `pbd-host-info-1` | `host` `windows`, `wine` or `other`; how it was found; the cost of four system calls |
| `--pbd-clips-probe` | `pbd-clips-probe-1` | `available`: whether video clips can be encoded |
| `--pbd-ppu-codegen` | `pbd-ppu-codegen-1` | `identity`: the name of the compiled game code under these settings |

Check `--pbd-features` before relying on these features.

| Feature | Allows |
| --- | --- |
| `rank-stakes-1` | The command `rank_stakes`, ranks in `next_set`, the menu key `rank`, `PBD_RANK_BADGES`, `rankScreens` |
| `ranked-notices-1` | The menu keys `placing`, `rival`, `link`, `countdown_row`, `card`, `ping`, `pill`, and `mode`, `character`, `placement` |
| `opponent-results-1` | The menu key `opponent` |
| `character-ranks-1` | `ranks` and `rankProfiles` |
| `watch-fast-forward-1` | Showing the catch-up of a watcher as it runs |
| `watch-turn-1`, `watch-turn-confirm-1` | The watcher's own turn, and its answer |
| `watch-view-1` | Handing the saved display settings to a watching game |

The host counts as Wine when `ntdll` has `wine_get_version`, or when `HKCU\Software\Wine` and `system32\winecfg.exe` both exist. The four calls
are `GetThreadTimes`, `VirtualProtect`, a write fault on a protected page and one read of the clock. A value that was not measured is null.

## The pads for the launcher's own pages

`--pbd-controller-stream <settings file> <process id>` opens no window. It reads the pads with the player's layout from the launcher's settings
file and prints one line of JSON at the start and at every change, until the process with that id ends, nobody reads any more or, on
Linux, a termination signal comes. The launcher moves in its menus and tests buttons with it. The exit code is 2 for wrong arguments, 3 when
the build or the PC cannot read pads, otherwise 0.

| Field | Meaning |
| --- | --- |
| `version` | 1 |
| `pads` | The connected pads |
| `owner`, `sequence` | The last active pad's `id` and the activity counter reported by the controller backend |

A pad has `id`, `key`, `name`, `index` and `family`. `logical` (which buttons are down) and `axes` are what the game would get, and `raw` holds the
buttons, axes and hats before the player's layout. `promptBindings`, `buttonType` and `clipButton` say what to draw for its buttons. The buttons
stand in the order of `names` in `core/input/pbd_controller_mapper.h`.

## A match game held ready

The launcher can start a game before a set is known. `PBD_MATCH_STANDBY_CHANNEL` names a folder. The game loads up to the character select, stops
there and waits.

| File | Writer | Schema | Meaning |
| --- | --- | --- | --- |
| `match-standby.json` | emulator | `pbd-match-standby-1` | The game waits. Names its generation, its checksums and what it accepts at the bind. |
| `match-bind.json` | launcher | `pbd-match-bind-1` or `pbd-match-bind-2` with `autoDelay` | Set seed, side, ports, address and delay rules. Up to 8,192 bytes. |
| `match-bound.json` | emulator | `pbd-match-bound-1` | Bound. The set channel in the same folder is read from here on. |
| `match-activate.json` | launcher | `pbd-match-activate-1` | Go. Only for a bind that asks for it, and then within ten seconds. |
| `match-standby-end.json` | emulator | `pbd-match-standby-1` | The wait ended without a game, with `reason` and `waitedMs` |
| `match-return.json` | launcher | `pbd-match-return-1` | Load the start state again and wait for the next set. Up to 65,536 bytes. |
| `match-released.json` | emulator | `pbd-match-released-1` | The old game is gone and the new one is loading |

- A bind repeats the generation and checkpoint, emulator and recipe hashes. Activation takes exactly `schema`, `setId`,
  `nativeGeneration` and `checkpointSha256`.
- The address must be written in digits. A name is refused.
- Which later fields a bind may carry, and what each stands beside, is listed in `core/match/pbd_match_bind.h`.
- A `spectator-session.json` in the folder instead of a bind turns the game into one that watches.
- `match-return.json` may set only switches that start with `PBD_`, and none that start with `PBD_PEER_AUTH_`. The key never travels in a file: the
  emulator asks the launcher for it over a pipe that only the two processes have.
- The switches in `fixed_names` (`core/session/pbd_environment_names.h`), `PBD_DISPLAY_SHAPE` and `PBD_MOVE_TRACE` among them, stay as the process
  started. A changed value prevents release. Check the log for the switch and start a fresh game.

`PBD_LOCAL_STANDBY_CHANNEL` does the same for a game without an opponent. It writes `local-ready.json` (`pbd-local-standby-1`) and waits for
`local-activate.json` (`pbd-local-activate-1`). Both carry the 36 characters of `PBD_LOCAL_STANDBY_TOKEN` and the generation.

## One step of a session

The emulator stops the game once per frame, at the same instruction. This is a step. It is numbered from the start of the session, and the number
never goes back, although the game's own counters start again with every round. `PBD_ROUND_LIFECYCLE` stands for this and is always on under
`direct-v1`. [ARCHITECTURE.md](../ARCHITECTURE.md#words-for-a-frame) explains boundary, tick and the other words that the code uses for it.

Every step after the first is one of two kinds:

| Kind | The game's battle counters | Refused with |
| --- | --- | --- |
| Fight step | Exactly one battle frame ran: all four counters moved by one | `tick_witness_not_exactly_one_tick` |
| Any other step | The battle counter stood still | `tick_witness_counter_moved` |

In both, the battle counter must equal its first value plus the number of fight steps, otherwise `tick_witness_fight_count`. A new match sets the
battle counter back in a menu. Counting then starts from the new value.

A step whose battle counters cannot be read is not judged, and the log says so. The first step that reads them again takes the number of fight
steps in between from the battle counter itself. A counter that moved further than those steps could move it is refused with
`tick_witness_fight_count`.

A session runs through all scenes of the game. A test run without a session accepts only the two battle scenes, 17/44 and 16/44 (scene and pending
scene), or those that `PBD_FIXTURE_SCENES` names. Without `PBD_ROUND_LIFECYCLE` it stays inside one round and in the first of these scenes, and
every step must be a fight step. In a diagnostic build `PBD_ROUND_TRANSITIONS=1` lets such a run go on past the end of its round and records what
would have ended it.
