# Checks

Run the commands from the repository root with Python 3.12, CMake, Ninja and a C++20 compiler.
On Windows use a Visual Studio x64 developer prompt. The fork's [main workflow](.github/workflows/pbd-checks.yml)
runs on pushes, pull requests and manual starts. Its Windows job skips pull requests.
Pull requests also run the [upstream workflow](.github/workflows/rpcs3.yml). A change needs the fork's checks and the upstream Windows MSVC and
Linux x64 jobs to pass. The fork has no release for macOS, FreeBSD, ARM64 or Windows Clang: those jobs show
whether a change breaks upstream's other builds, and a failure there does not hold it back.
`setup-dependencies.ps1` checks the `3rdparty/` tree against [dependencies.lock.json](tools/pbd/dependencies.lock.json).
It checks `.gitmodules`, `llvm.lock`, `.ci/setup-windows.sh` and `.github/workflows/rpcs3.yml` against the pinned RPCS3
commit and refuses staged or unstaged changes to those paths or `3rdparty/`.

## Formatting and platform boundaries

```sh
python tools/pbd_check_format.py
python tools/pbd_check_format.py --changed <base>
python tools/pbd_check_text.py
python tools/pbd_check_notices.py
python tools/pbd_check_notices.py --changed <base>
python -m unittest discover -s tools -p "test_pbd_check_notices.py"
python -B tools/pbd_check_assets.py
python -B -m unittest discover -s tools -p "test_pbd_check_assets.py"
python -m unittest discover -s tools -p "test_pbd_check_core.py"
python tools/pbd_check_core.py
python tools/pbd_check_core.py --changed <base>
```

The format check uses clang-format 20.1.8. The text check looks for signs of double encoding.
The notice check wants a dated change notice in each upstream file the fork changed, and with `--changed` one that covers the
new commits. `python tools/pbd_check_notices.py --write` adds and dates them for the files you are changing. The asset check compares
the checkout with [the inventory](docs/pbd-assets.json). The core check limits includes and emulator names in
`rpcs3/Emu/PBD/core`, checks Windows headers and calls outside platform adapters and compares session end names
with [the table](docs/design/session-ends.md). CI also checks the [upstream file list](SOURCE.md#changed-upstream-files). Replace
`<base>` with the commit your change starts from. The format check compares committed lines through `HEAD`.
The platform check also sees working tree changes to tracked integration files. On Windows,
`python tools/pbd_check_core.py --compile` also checks each core header in isolation with MSVC.

## Standalone core

```sh
git submodule update --init -- 3rdparty/zstd/zstd
cmake -S core -B build/core -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/core
ctest --test-dir build/core --output-on-failure --no-tests=error
```

Install zstd and GoogleTest as described in [the core build](docs/core-target.md).
The build checks each core header on its own. The tests run the example host and the suites listed in `core/tests.cmake`.
The timestamp test expects a varying clock with `PBD_BATTLE_CLOCK` unset, empty or `0` and a constant one with
`1`, `2`, `00` or `true`.

The "PBD memory checks" workflow builds core and these tests again with GCC's address and undefined behaviour checkers, and once
more with its thread checker. Weekly and manual runs also [fuzz](docs/core-target.md#fuzzing) the `link`, `peer`,
`replay`, `spectator`, `text` and `viewer` readers. The steps are in [pbd-memory-checks.yml](.github/workflows/pbd-memory-checks.yml).

The native program has a build with the same address and undefined behaviour checkers. `-DPBD_MEMORY_CHECK=ON` puts them into
the PBD sources and their tests. The "Linux memory-checked" job in the main workflow builds `rpcs3_test` with
diagnostics off. Set `QT_QPA_PLATFORM=offscreen` and `ASAN_OPTIONS=detect_leaks=0` to run the tests by hand as in CI.

`-DPBD_THREAD_CHECK=ON` does the same with the thread checker, and no job runs it. The checker needs address randomisation off,
also while the build lists the tests:

```bash
cmake --preset pbd-linux -B build-thread -DPBD_THREAD_CHECK=ON
export QT_QPA_PLATFORM=offscreen
setarch "$(uname -m)" -R cmake --build build-thread --target rpcs3_test
echo 'race:QCoreApplicationPrivate::sendPostedEvents' > thread.supp
TSAN_OPTIONS="suppressions=$PWD/thread.supp" setarch "$(uname -m)" -R build-thread/bin/rpcs3_test --gtest_filter='Pbd*'
```

The suppression covers Qt's event queue. When Qt is built without the thread checker, its locks can be invisible to the checker.

## Native program

The Windows job builds the player and runs the native suites on pushes and manual runs.
On pull requests the upstream Windows job builds it instead. [BUILDING.md](BUILDING.md) lists the tools and disk space
these commands need. Use a clean checkout at a short path for `-ReleaseBuild`.

```powershell
.\tools\test_pbd_setup_dependencies.ps1
.\tools\pbd\setup-dependencies.ps1
.\tools\pbd\build-rpcs3.ps1 -ReleaseBuild -Jobs 4
$env:QT_QPA_PLATFORM = 'offscreen'
$env:PATH = (Join-Path $PWD 'bin') + ';' + $env:PATH
.\build\lib\Release-x64\rpcs3_test.exe
```

The Linux player job links the program and runs the native suites with diagnostics off. The Linux diagnostic job runs them
with diagnostics on. On your own system the preset builds the player job's two targets into `build/linux`:

```sh
cmake --preset pbd-linux
cmake --build --preset pbd-linux
QT_QPA_PLATFORM=offscreen ctest --test-dir build/linux -R '^Pbd' --output-on-failure --no-tests=error
```

For the diagnostic build, configure a separate directory with `-DPBD_DIAGNOSTIC_BUILD=ON` and `-DBUILD_RPCS3_TESTS=ON` and
build the `rpcs3_test` target. After the player checks the Windows job rebuilds the test target with diagnostics on,
runs twelve selected diagnostic cases and checks the test report for each one.
See [the workflow](.github/workflows/pbd-checks.yml) for all configurations.

### USB devices

`PbdUsbConfiguration` loads the emulator's input settings in memory. It checks the default, older profiles,
live changes and the choice at the next boot. It opens no devices.

For changes to the USB handler, boot with an emulated device and Host USB passthrough off. Check that the guest
receives a transfer completion. Host enumeration and hotplug registration should stay idle. Repeat with passthrough
on and a supported device, then disconnect it and check that the guest still sees the emulated device.

## Packet and build checks

```sh
python -B -m unittest discover -s tools -p "test_atrac_failure.py"
cd tools
python -B -m unittest test_pbd_build_family test_pbd_native_projects test_pbd_check_format test_pbd_check_text
```

The first checks how a sample log of a rejected ATRAC packet is read, validated and exported. The others check the identity of the
linked program, the lists of native tests, and the two checks of formatting and text.

## Windows checks for local changes

Run these from the repository root in an x64 developer prompt. The first command checks how MSVC records
paths that contain spaces. The second measures the cost of counting diagnostic bytes with an in-memory writer. The third
creates hidden Qt windows and checks that those of a hosted game stay out of the taskbar and Alt+Tab. It needs the Qt that
`setup-dependencies.ps1` restores, and the Windows job runs it too.

```powershell
.\tools\test_pbd_build_arguments.ps1
python tools/bench_pbd_diagnostic_file.py
.\tools\test_qt_window_shell.ps1
```

To check the mixer label on a machine with an audio output, run `.\tools\test_audio_session_identity.ps1`.
It starts a separate audio session, sets its volume and mute state, and checks both after changing the label.

## Standalone checks

The CI jobs for Linux run these two.

- `tools/pbd/vulkan_device_check.cpp` needs the Vulkan headers and no graphics card. It checks that creating the device
  gives up fullscreen exclusive when a driver lacks it, and keeps every other request:

  ```sh
  mkdir -p build
  g++ -std=c++20 -Wall -Irpcs3 -o build/vulkan_device_check tools/pbd/vulkan_device_check.cpp
  build/vulkan_device_check
  ```
- `python3 tools/pbd/check-controller-stream.py --executable <rpcs3> --workspace <folder>` starts the Linux program's
  controller helper and checks that it reports the pads and closes on SIGTERM. It leaves its records in the folder.

## Corrections on one PC

`PbdCorrectionRun` and `PbdThrowBreakSession` in the native suites run corrections from the late word to their end. They
call the session where the game's code calls it, with a small stand-in for the game (`rpcs3/tests/pbd/stand_in_fight.h`).

A [diagnostic build](#native-program) can also take the real game back without another PC. One run does one of these:

- `PBD_TICK_CORRECT_AT`, `PBD_TICK_CORRECT_DEPTH` and `PBD_TICK_PREDICT_RAW` force one correction. The steps before `AT`, as
  many as `DEPTH` says (1 to 8), run with `PREDICT_RAW` as port 0's word. Then the game goes back once and runs them with
  their own words.
- `PBD_TICK_ROLL_BEGIN`, `PBD_TICK_ROLL_END` and `PBD_TICK_ROLL_DELAY` hold back the words of both ports. From `BEGIN` to
  `END` each word counts as known only `DELAY` steps late (1 to 8). Until then the game runs with the newest known words, and
  it goes back wherever those were wrong.

For both checks set `PBD_TICK_PROBE_PAGES`, `PBD_TICK_PROBE_OUTPUT`, `PBD_BATTLE_CLOCK=2` and a `PBD_TICK_RING` larger
than the depth or delay and at most 16. Use the same `PBD_SESSION_REPLAY` for both runs and a fresh `PBD_TICK_TRACE`
for each. Compare the corrected `combat` values with those of a run without corrections. They should agree at every step. `tick-correction.jsonl` has a
row for each correction. [environment-controls.md](docs/environment-controls.md) lists the switches.

## Two PCs

The native suites play a correction, the link and the receiver in one process, without the game. Only a match shows that
two games stay equal. You need two PCs, Windows or Linux in any mix, with your own copy of the game on each, and the launcher.

1. Commit the change and build that clean commit on both PCs. Check the [build family](docs/pbd-build-family.md) matches.
2. On both PCs get the source of the launcher ([Project Backdash repositories](https://github.com/project-backdash)). In
   its `runtime-source.json` set `sourceTree` to what `git rev-parse "HEAD^{tree}"` prints in the emulator's clone.
3. Follow the launcher's `RUNTIME.md` on both PCs. It builds the launcher, puts your emulator into a new folder and runs
   Setup. An installed launcher takes only the emulators it was signed with, so this check needs the launcher from source.
4. On one PC open Play a friend and host a room. On the other PC join it with the code.
5. Play a set with a rematch and a return to the character select, then leave.
6. On both PCs find the run for that set in `userdata/sessions/runs` inside the folder of step 3.
   Missing or incomplete records can mean a write failed. Check the following when the records are available.
   - `peer-transport.jsonl` has no row of type `hash_mismatch`, and its `session_barrier` row after each fight has
     `ended_compared` above 0.
   - `match-summaries.jsonl` has a row for each game. `corrections_depth_1_to_8_plus` shows how often the game went back;
     with only zeros the match tested no correction, so play over a longer connection.
   - `reasonCode` in `session-ended.json` says how the set ended, for example `user_stopped` or `peer_session_ended`.
     A failed guard can have its own code or appear as `guard_failed` with the cause in `guardDetail`.

[diagnostic-records.md](docs/diagnostic-records.md) explains the files. If you cannot play such a match, run the native
suites, say so in the pull request and ask a maintainer to play it.

## Before a change lands

- Run the native suites for the code it touches.
- A change to online execution also needs a match between [two PCs](#two-pcs).
- If it changes an upstream file that the fork left alone before, add the file to the
  [list in SOURCE.md](SOURCE.md#changed-upstream-files). A CI job compares the list with the tree.
- If it changes any upstream file, run `python tools/pbd_check_notices.py --write` before you commit, so the file's notice has
  today's date. A change under `3rdparty/` also needs the new tree in [the lock](tools/pbd/dependencies.lock.json).
- Update [ARCHITECTURE.md](ARCHITECTURE.md) when an entry point or contract changes.

[CONTRIBUTING.md](.github/CONTRIBUTING.md) covers reports, patches and naming. [KNOWN-DEBT.md](KNOWN-DEBT.md) lists
open structural work.
