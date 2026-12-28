PROJECT BACKDASH emulator
=========================

This is RPCS3, the open-source PlayStation 3 emulator, with rollback netplay, lobby sets, replays, spectating and
Practice added for one game: Tekken 5: Dark Resurrection Online (title ID NPUB30009). It is the emulator half of
PROJECT BACKDASH (PBD, https://backdash.gg). The PBD launcher, a program with a repository of its own, sets the game up from
the files the player supplies and starts this emulator.

This independent project has no affiliation with or endorsement from Bandai Namco, Sony or the RPCS3 project.

Get the emulator source by cloning the [Project Backdash RPCS3 repository](https://github.com/project-backdash/rpcs3).
[BUILDING.md](BUILDING.md) explains how to select the matching version and build it.
[SECURITY.md](SECURITY.md) says what the emulator trusts and how to report a weakness.

## Player limits

- Rollback runs up to 8 frames past the last remote input received, then waits (a ring of 9 checkpoints).
- A player can choose an input delay of 0 to 5 frames. A match with automatic delay opens at 4 frames and then takes a value of at most 3.
- The game runs at 60 Hz. Both PCs compare hashes of confirmed frames; a difference that lasts a second in a running scene ends the set.

## Platforms

The launcher supports Windows x64 and a Linux x64 AppImage beta.
See [platform limits](KNOWN-DEBT.md#platforms) for differences in input, clip recording and diagnostics.

## Building

[BUILDING.md](BUILDING.md) has the requirements and steps for Windows and Linux. [CHECKS.md](CHECKS.md) lists the
checks and the CI jobs that run them.

## Reading the code

[ARCHITECTURE.md](ARCHITECTURE.md) describes the layers, one frame, the threads and the state owners, and says
[where to start](ARCHITECTURE.md#entry-points) for each area. The design notes are in [docs/design](docs/design).
[SOURCE.md](SOURCE.md) lists the upstream files that the fork changes.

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
digests) and the fighter and stage names the fork displays. [SOURCE.md](SOURCE.md#compatibility-identifiers) says where.

## Contact

Report a problem from the launcher's Help menu, open an issue, or follow
[CONTRIBUTING.md](.github/CONTRIBUTING.md). Email deesam@backdash.gg.
