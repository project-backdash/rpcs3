<!-- Modified by Project Backdash, 2026-12-10 to 2026-12-29. -->
# Building

Run these commands from a full Git clone of [Project Backdash RPCS3](https://github.com/project-backdash/rpcs3).
Keep it separate from installed games and user data. To match a launcher release, find its
`runtime-source.json` field `sourceTree` in the second column of `git log --all --format="%H %T"`.
Check out the commit in the first column. In a clean checkout, `git rev-parse "HEAD^{tree}"` must print that tree ID.

The Windows scripts check for upstream commit `47599599a4cea37f350eb0936d7c5e4de6f7bf57` in the history.
Both builds need Git and pinned submodules. A source ZIP lacks these.

For just the rules and codecs, [build the core tests](docs/core-target.md) without configuring RPCS3.

## Windows x64

- Visual Studio 2026 with the C++ x64 tools, MSBuild, CMake and Ninja.
- Git, `curl.exe` and Python 3 on PATH.
- A clone path of at most 80 characters, such as `C:\src\pbd`, for the linker.
- Setup checks for 9 GiB free and the build for 5 GiB. Leave more room for a clean build.
  These are [minimums to start](tools/pbd/storage-policy.json).

**By default, setup accepts the Vulkan SDK licences for you.** It downloads the LunarG Vulkan SDK 1.4.341.1
installer from the Dropbox URL in [the lock file](tools/pbd/dependencies.lock.json), verifies it and runs it with
`--accept-licenses` and `copy_only=1` under `build\deps\VulkanSDK\1.4.341.1`. To skip the download and installer,
append `-VulkanSdk "C:\path\to\SDK"` to all three commands using your SDK root.

```powershell
powershell -ExecutionPolicy Bypass -File tools\pbd\setup-dependencies.ps1
powershell -ExecutionPolicy Bypass -File tools\pbd\build-rpcs3.ps1 -CheckOnly
powershell -ExecutionPolicy Bypass -File tools\pbd\build-rpcs3.ps1 -Jobs 4
```

[Setup](tools/pbd/setup-dependencies.ps1) checks archive sizes and hashes, restores the locked packages including
Qt 6.12.0 and LLVM 22.1.8, and initializes submodules except LLVM, FAudio and Feral GameMode.
[`-CheckOnly`](tools/pbd/build-rpcs3.ps1) checks prerequisites without building or checking free space.
The build writes `bin\rpcs3.exe`. Logs under `build\pbd-logs` include a source patch and copies of untracked,
non-ignored files. Inspect them before sharing.

## Linux x64

Run the commands below in Bash. The [preset](CMakePresets.json) uses `gcc-13`, `g++-13`, CMake 3.28 or newer and Ninja. Install Python 3,
pkg-config, GoogleTest, GoogleMock and the [host libraries](#linux-host-libraries). The first build compiles
LLVM and SDL from their submodules. Use a single [Qt kit](3rdparty/qt6.cmake) of version 6.7.0 or newer with
Multimedia, SVG and the matching GUI private headers. Qt 6.10 and later also need the kit's `Qt6::GuiPrivate` target.

```sh
git submodule update --init --recursive
cmake --preset pbd-linux
cmake --build --preset pbd-linux    # two parallel jobs by default
```

The build writes `build/linux/bin/rpcs3` and `build/linux/bin/rpcs3_test`.

## After the build

The launcher supplies the files and switches for a session. See its `RUNTIME.md` for assembly and
[CHECKS.md](CHECKS.md#two-pcs) for a match. To print the compiled lobby features without a game or launcher, run

```powershell
.\bin\rpcs3.exe --pbd-features | Out-String
```

```sh
build/linux/bin/rpcs3 --pbd-features
```

Expect one JSON line with schema `pbd-features-1` and a `features` list. See the
[other commands](docs/pbd-session-contract.md#commands-without-a-game) for more checks.
To play, assemble the matching runtime and run launcher Setup with your game, licence and firmware.
Try Practice, then a two-PC set and its replay.

## Tests

```powershell
$env:PATH = (Join-Path $PWD 'bin') + ';' + $env:PATH
.\build\lib\Release-x64\rpcs3_test.exe --gtest_filter=Pbd*
```

On Linux use `QT_QPA_PLATFORM=offscreen build/linux/bin/rpcs3_test --gtest_filter='Pbd*'`.
The [Windows](rpcs3/tests/pbd/pbd_tests.props) and [CMake](rpcs3/tests/pbd/pbd_tests.cmake) lists name the suites.
Run from the repository root so the tests can find [their fixtures](rpcs3/tests/pbd/fixtures/notices).
See [CHECKS.md](CHECKS.md) for other checks.

## Build options

- Local edits affect the [build family](docs/pbd-build-family.md) used for online play. To refuse local changes,
  pass `-ReleaseBuild` to the Windows build script or `-DPBD_RELEASE_BUILD=ON` at CMake configuration.
- Both recipes build the player. For diagnostics use a separate CMake directory with `-DPBD_DIAGNOSTIC_BUILD=ON`.
  On Windows the script forces diagnostics off. The [Windows CI job](.github/workflows/pbd-checks.yml)
  passes `/p:PbdDiagnosticBuild=true` directly to MSBuild for the test program and its libraries.
  This replaces player objects in `build\`.

## Linux host libraries

Install development headers and libraries for OpenGL, GLEW, OpenAL, zlib, curl, FFmpeg (avcodec, avformat,
avutil, swresample, swscale), your window system and audio backends. Install the Vulkan loader and headers
for the launcher, and libevdev and libudev for evdev pads. [CMake](3rdparty/CMakeLists.txt) can configure
without Vulkan or evdev, leaving out that support.

The [native CI job](.github/workflows/pbd-checks.yml) uses `rpcs3/rpcs3-ci-jammy:2.3` with its own toolchain,
LLVM, SDL and Qt. For a Qt kit outside the system search path, adjust the prefix in the configure step, for example

```sh
cmake --preset pbd-linux -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.0/gcc_64"
```

If GCC 13 has different names, pass `-DCMAKE_C_COMPILER=/usr/bin/gcc -DCMAKE_CXX_COMPILER=/usr/bin/g++`
with the actual paths on the same configure command.
