<!-- Modified by Project Backdash, 2026-12-10 to 2026-12-29. -->
PROJECT BACKDASH emulator
=========================

This is RPCS3, the open-source PlayStation 3 emulator, with rollback netplay, lobby sets, replays, spectating and
Practice added for one game: Tekken 5: Dark Resurrection Online (title ID NPUB30009). It is the emulator half of
PROJECT BACKDASH (PBD, https://backdash.gg). The PBD launcher, a program with a repository of its own, sets the game up from
the files the player supplies and starts this emulator.

This independent project has no affiliation with or endorsement from Bandai Namco, Sony or the RPCS3 project.

## Reading the code

[Rollback in one match](docs/rollback.md) follows a late input from prediction to correction.

| Start with | Code |
|---|---|
| Match loop | [PPU callback](rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session.cpp) and [boundary::run_steps](rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_run.cpp) |
| Input | [Choose both words](rpcs3/Emu/PBD/emulator/input/pbd_input_selection.cpp) and [pass them to the game](rpcs3/Emu/PBD/emulator/rollback/pbd_tick_input.cpp) |
| State | [Capture a checkpoint](rpcs3/Emu/PBD/emulator/rollback/pbd_tick_checkpoint.cpp) and [restore it](rpcs3/Emu/PBD/emulator/rollback/pbd_checkpoint_restore.cpp) |
| Network | [Datagram layout](rpcs3/Emu/PBD/core/peer/pbd_peer_message.h) and [receiver](rpcs3/Emu/PBD/emulator/peer/pbd_peer_receiver.cpp) |

[Architecture](ARCHITECTURE.md#entry-points) covers the other modes, threads and state owners.
[SOURCE.md](SOURCE.md#changed-upstream-files) lists the changes to RPCS3.
[SECURITY.md](SECURITY.md) describes trust boundaries and how to report a weakness.

## Player limits

- An online match uses up to nine checkpoints and can predict up to eight frames. A match can wait for input sooner.
- The player can choose zero to five frames of manual delay. Auto and manual choices below four open at four frames.
  The manual choice takes effect at the opening adjustment. Auto targets at most three frames of input delay.
  Lockstep play can queue inputs further ahead.
- Both PCs compare hashes of confirmed frames. Only [persistent disagreement in a running scene](ARCHITECTURE.md#peer-contract)
  ends a set on this evidence. Missing reports alone do not.

## Platforms

The launcher supports Windows x64 and a Linux x64 AppImage beta.
See [platform limits](KNOWN-DEBT.md#platforms) for differences in input, clip recording and diagnostics.

## Building

[BUILDING.md](BUILDING.md) covers selecting the matching source and building on Windows and Linux.
The [core tests](docs/core-target.md) run without building RPCS3. [CHECKS.md](CHECKS.md) lists the CI jobs.

## Licence

PBD is a modified copy of upstream RPCS3 at commit
[`47599599a4cea37f350eb0936d7c5e4de6f7bf57`](https://github.com/RPCS3/rpcs3/commit/47599599a4cea37f350eb0936d7c5e4de6f7bf57).
Please report PBD problems to PBD. The RPCS3 project does not support this fork. Upstream's README is
[README.rpcs3.md](README.rpcs3.md).

Copyright © 2026 DeeSam for the PROJECT BACKDASH changes. The emulator is licensed under the GNU General Public
License version 2 only, like upstream RPCS3 ([LICENSE](LICENSE)).

| Path | Licence |
|---|---|
| `3rdparty/` and submodules | Each library's own licence. Initialize submodules to inspect their files |
| `rpcs3/Emu/RSX/Overlays/PbdFonts/` | SIL Open Font License 1.1 (`OFL-PBD.txt`, `OFL-Barlow.txt`) |
| `rpcs3/Input/pbd_gamecontrollerdb.h` | zlib, from SDL_GameControllerDB (`pbd_gamecontrollerdb.LICENSE`) |

The repository includes no game packages, game updates, firmware, personal licence files, service credentials,
saved games or savestates. Supply your own game, licence and firmware. RPCS3's built-in constants remain in the
source. [SOURCE.md](SOURCE.md#compatibility-identifiers) points to the checks for game compatibility and the tables of
fighter and stage names.

## Contact

See [Reporting a problem](.github/CONTRIBUTING.md#reporting-a-problem) for PBD support.
