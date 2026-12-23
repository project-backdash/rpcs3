PROJECT BACKDASH emulator
=========================

This is RPCS3, the open-source PlayStation 3 emulator, with rollback netplay, lobby sets, replays, spectating and
Practice added for one game: Tekken 5: Dark Resurrection Online (title ID NPUB30009). It is the emulator half of
PROJECT BACKDASH (PBD, https://backdash.gg). The PBD launcher sets the game up from the files the player supplies and
starts this emulator.

Get the emulator source by cloning the [Project Backdash RPCS3 repository](https://github.com/project-backdash/rpcs3).
[BUILDING.md](BUILDING.md) explains how to select the matching version and build it.

## Player limits

- Rollback runs up to 8 frames past the last remote input received, then waits (a ring of 9 checkpoints).
- Input delay is 0 to 6 frames. Automatic delay chooses at most 3.
- The game runs at 60 Hz. Both PCs compare confirmed-frame hashes and stop on a mismatch.

## Platforms

Players use Windows. Linux builds from the same source; what it still lacks is listed in
[KNOWN-DEBT.md](KNOWN-DEBT.md#platforms).

## Building

[BUILDING.md](BUILDING.md) has the requirements and steps for Windows and Linux. [CHECKS.md](CHECKS.md) lists the
checks and the CI jobs that run them.

## Entry points

Paths are under `rpcs3/Emu/PBD/` unless they start with `rpcs3/`. [ARCHITECTURE.md](ARCHITECTURE.md) describes the
layers, threads and state owners; [SOURCE.md](SOURCE.md) lists every file the fork adds or changes.

| Area | Start here |
|---|---|
| Frame boundary and rollback | `emulator/rollback/pbd_rollback_session.cpp`, `pbd_boundary_dispatch.cpp`, `pbd_correction_execution.cpp` |
| Peer link | `emulator/peer/pbd_peer_configuration.h`, `pbd_peer_poll.h`, `pbd_peer_receiver.h`; wire codec `core/peer/pbd_peer_message.h` |
| Game callbacks | `emulator/game/pbd_fn_hook.cpp`; game identifiers in `core/game/pbd_supported_game.h` |
| Lobby sets | `core/match/pbd_set_channel.h`, `pbd_lobby_set_driver.h`; `emulator/match/pbd_direct_match.cpp` |
| Replays | `emulator/replay/pbd_live_replay.cpp`; `core/replay/pbd_match_recording.h`, `pbd_replay_game_file.h` |
| Spectating | `core/match/pbd_spectator_local_channel.h`; `emulator/match/pbd_spectator_boundary_steps.h`, `pbd_spectator_session.cpp` |
| Practice | `emulator/practice/pbd_practice_native.cpp`; the models in `core/practice` |
| Input | `core/input`; `rpcs3/Input/pbd_pad_*`, `rpcs3/Emu/Cell/Modules/pbd_pad_*` |
| Display and window | `core/display`; `rpcs3/Emu/RSX/Overlays/pbd/`, `rpcs3/rpcs3qt/pbd_game_window*` |

The design notes are in [docs/design](docs/design).

## Licence

PBD is a modified copy of upstream RPCS3 at commit
[`47599599a4cea37f350eb0936d7c5e4de6f7bf57`](https://github.com/RPCS3/rpcs3/commit/47599599a4cea37f350eb0936d7c5e4de6f7bf57).
RPCS3's contributors do not support it; report PBD problems to PBD. Upstream's README is
[README.rpcs3.md](README.rpcs3.md).

Copyright © 2026 DeeSam for the PROJECT BACKDASH changes. The emulator is licensed under the GNU General Public
License version 2 only, like upstream RPCS3 ([LICENSE](LICENSE)).

| Path | Licence |
|---|---|
| `3rdparty/` and the submodules | each library's own licence, in its folder |
| `rpcs3/Emu/RSX/Overlays/PbdFonts/` | SIL Open Font License 1.1 (`OFL-PBD.txt`, `OFL-Barlow.txt`) |
| `rpcs3/Input/pbd_gamecontrollerdb.h` | zlib, from SDL_GameControllerDB (`pbd_gamecontrollerdb.LICENSE`) |

The repository holds no game packages, firmware, licence files, keys, saved games or savestates; players supply the
game themselves. It holds the identifiers the emulator checks against the loaded game (guest addresses and SHA-256
digests) and the fighter and stage names the fork displays. [SOURCE.md](SOURCE.md#compatibility-identifiers) lists
them.

## Contact

Report a problem from the launcher's Help menu, open an issue, or follow
[CONTRIBUTING.md](.github/CONTRIBUTING.md). Email deesam@backdash.gg.
