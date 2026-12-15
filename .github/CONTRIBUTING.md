# Contributing to the PROJECT BACKDASH emulator

This repository is the emulator half of PROJECT BACKDASH (PBD). It is a modified copy of RPCS3, not an RPCS3 project.
Please never report PBD problems to RPCS3 or ask for PBD help in RPCS3's channels: the RPCS3 team does not support this
fork.

## Reporting a problem

- In the PBD launcher, use **Report a problem** in Help. You review the recent logs and PC details before they are sent,
  and they are what we need to find the cause.
- Or open an issue here, or write to deesam@backdash.gg. Say which PBD version you run, what you were doing (an online
  set, Practice, a replay or spectating), what happened and what you expected.
- Never attach game files, firmware, save data or savestates.

## What this repository and its releases never contain

Keep these out of public source, release assets and issue attachments:

- Player game packages (`.pkg`), licences (`.rap`), game executables and game data archives.
- Firmware, saved games, full savestates, full guest-memory snapshots, and PPU, SPU and shader caches.

The compatibility identifiers that are included are listed in [SOURCE.md](../SOURCE.md#compatibility-identifiers).
Replay and spectator records contain game state as well as inputs. Build test data from invented values,
including nested state, timing, session identifiers and expected results. Use synthetic catalogues, traces and recordings
for patches and examples too.

## Changing the code

Start with [ARCHITECTURE.md](../ARCHITECTURE.md), the map of what the fork adds and where it connects to RPCS3.

- [CHECKS.md](../CHECKS.md) describes the formatting and test commands that run, and the separate review
  guidance. [KNOWN-DEBT.md](../KNOWN-DEBT.md) records open structural work without implying that CI enforces it.
- Follow [BUILDING.md](../BUILDING.md#project-backdash) for Windows or Linux.
  `tools\pbd\build-rpcs3.ps1 -CheckOnly` tells you what is missing without building.
- The unit tests are GoogleTest tests in `rpcs3\tests\pbd`, one `<module>_test.cpp` each, listed in
  `pbd_tests.props` and `pbd_tests.cmake` there. The solution build makes them into
  `build\lib\Release-x64\rpcs3_test.exe`; `rpcs3_test --gtest_filter=Pbd*` runs them. Use `check` from `pbd_test.h`,
  which also works in release builds. Run the tests of the code you touched, and add one for a bug fix that fails
  without the fix.
- Changes to the netcode, the session code or the emulator core also need a set played between two PCs. During online
  play both PCs compare their game state every frame, so a difference shows up as soon as it happens.
- Include the host, compiler, test filter and results. Distinguish source tests from games played.
  After staging source changes, regenerate the inventory with `python tools/pbd_source_md.py --staged`.
- Commits: a subject of 72 characters or less that says what changed, a body that says why and carries the evidence,
  and one logical change per commit.
- Comments say why the code is the way it is. They never name people, tools or the history of a change; git keeps the
  history.

## Upstream RPCS3

A fix here that would also help RPCS3 is offered to RPCS3 under its own rules (see [CONTRIBUTING.rpcs3.md](CONTRIBUTING.rpcs3.md)),
by a person who owns and understands the change.

## Licence

By contributing, you agree that your contribution is licensed under the GNU General Public License, version 2 only,
like the rest of RPCS3 ([LICENSE](../LICENSE)).
Preserve the original notices for RPCS3, its libraries, the controller database and fonts.
