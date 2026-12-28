# Building

## PROJECT BACKDASH

Clone the [Project Backdash RPCS3 repository](https://github.com/project-backdash/rpcs3) to get the emulator source.
For a particular launcher release, choose the emulator commit whose tree matches `sourceTree` in that release’s
`runtime-source.json`. Run `git rev-parse "HEAD^{tree}"` in your checkout to verify the match.

The build scripts need upstream RPCS3 commit `47599599a4cea37f350eb0936d7c5e4de6f7bf57` in the Git history and the pinned
submodules. A GitHub source ZIP or a shallow clone does not supply those. Keep the clone apart from an installed game and
its user data.

The steps below build the player flavour. For the diagnostic flavour, configure a separate build directory with
`-DPBD_DIAGNOSTIC_BUILD=ON` (CMake) or pass `/p:PbdDiagnosticBuild=true` to MSBuild, as the last step of the `windows` job in
[pbd-checks.yml](.github/workflows/pbd-checks.yml) does. MSBuild writes its objects over the player's in `build\`.

Source with local changes builds too, but online it can only play against a build with exactly the same changes.
A release build refuses such source: pass `-ReleaseBuild` to `build-rpcs3.ps1` or `-DPBD_RELEASE_BUILD=ON` to CMake.

### Windows x64

Requirements:

- Visual Studio 2026 with the C++ x64 tools, MSBuild, CMake and Ninja. Release builds use MSVC 14.51.
- Git and Python 3 on PATH.
- Free space on the drive that holds the clone. Dependency setup refuses to start with less than 9 GiB, the build with less
  than 5 GiB. What a clean build takes in all has not been measured, so leave more than that.
- A clone path of at most 80 characters, such as `C:\src\pbd`, so the linker's paths stay within their limit.

```powershell
powershell -ExecutionPolicy Bypass -File tools\pbd\setup-dependencies.ps1
powershell -ExecutionPolicy Bypass -File tools\pbd\build-rpcs3.ps1 -CheckOnly
powershell -ExecutionPolicy Bypass -File tools\pbd\build-rpcs3.ps1 -Jobs 4
```

The setup script restores the archives in [dependencies.lock.json](tools/pbd/dependencies.lock.json), checks their
sizes and SHA-256 hashes, and initializes the submodules. `-CheckOnly` checks the prerequisites without building. Both
scripts check free space first, except the build script with `-CheckOnly`.

The Vulkan SDK 1.4.341.1 is an installer from LunarG. The setup script downloads it from the Dropbox address that upstream
RPCS3 uses, runs it without asking and accepts the SDK's licences for you. The installer only copies the SDK into
`build\deps\VulkanSDK\1.4.341.1` and leaves the environment, the Vulkan layers and the shortcuts of the PC alone. If you
have an SDK already, give its folder to both scripts with `-VulkanSdk <folder>`. Then the installer is neither downloaded
nor run.

The Windows lock includes prebuilt LLVM 22.1.8, Qt 6.12.0 for MSVC, GoogleTest, 7-Zip and ccache. Setup skips
the LLVM, FAudio and Feral GameMode submodules. It puts the dependencies under `build\` and `packages\`.
The build writes `bin\rpcs3.exe` and logs under `build\pbd-logs`. See [SOURCE.md](SOURCE.md#building) to
compare a checkout with a release.

### Linux x64

Requirements: GCC and G++ 13, CMake 3.28 or newer, Ninja, Python 3, Qt 6.7.0 or newer, Vulkan headers, GoogleTest and
GoogleMock, and the [host libraries](#linux-host-libraries). The first build compiles LLVM from its submodule.
Install the Qt GUI private headers from the same kit as Qt itself. For Qt 6.10 and later, CMake also needs
the kit's `Qt6::GuiPrivate` target.

```sh
git submodule update --init --recursive
cmake --preset pbd-linux
cmake --build --preset pbd-linux    # two files at a time; add -j 8 for eight
```

The build writes `build/linux/bin/rpcs3` and the test program `build/linux/bin/rpcs3_test`.

### After the build

Started on its own, the program is RPCS3 with its usual window, which installs the firmware and starts games. The
supported game runs there as an ordinary offline game. Netplay with rollback, spectating, replays and Practice need the
switches and files that the PBD launcher prepares for each start. The launcher is a separate program with a repository of
its own. Its `RUNTIME.md` says how to put your build into it, and [CHECKS.md](CHECKS.md#two-pcs) how to play a match with it.

The smallest sign of the fork needs neither a game nor the launcher. This command prints the lobby features that the build
knows, and ends:

```powershell
.\bin\rpcs3.exe --pbd-features | Out-String
```

```sh
build/linux/bin/rpcs3 --pbd-features
```

[pbd-session-contract.md](docs/pbd-session-contract.md#questions-the-emulator-answers-without-a-game) lists the other
questions of this kind. The [tests](#tests) run the link, the receiver and the corrections in one process.

### Tests

```powershell
$env:PATH = (Join-Path $PWD 'bin') + ';' + $env:PATH
.\build\lib\Release-x64\rpcs3_test.exe --gtest_filter=Pbd*
```

On Linux run `build/linux/bin/rpcs3_test --gtest_filter='Pbd*'`. The tests are listed in
`rpcs3/tests/pbd/pbd_tests.props` and `pbd_tests.cmake`. Start the Windows program anywhere inside the clone: one test
reads files from `rpcs3/tests/pbd/fixtures/notices` and looks for them in the working folder and every folder above it.
[CHECKS.md](CHECKS.md) lists the other checks.

## Linux host libraries

CI builds the Linux program in the image `rpcs3/rpcs3-ci-jammy:2.3`, which brings its own compiler, LLVM, Qt, SDL and
Vulkan headers. The lists below are for a build on your own system with the preset, which builds SDL and LLVM and uses
the system's FFmpeg and curl. CI does not try these lists. CMake stops at a missing library and names it, with two
exceptions: without the Vulkan or evdev headers it builds a program without Vulkan or without evdev controllers.

Ubuntu 24.04:

    sudo apt-get install git cmake ninja-build gcc-13 g++-13 pkg-config python3 libasound2-dev libpulse-dev libjack-dev libsndio-dev libopenal-dev libglew-dev libvulkan-dev libx11-dev libwayland-dev libxkbcommon-x11-dev libudev-dev libevdev-dev libavcodec-dev libavformat-dev libavutil-dev libswresample-dev libswscale-dev libcurl4-openssl-dev zlib1g-dev libgtest-dev libgmock-dev libxcb-cursor0

Ubuntu 24.04 has no Qt 6.7, so take Qt from the [Qt Online Installer](https://www.qt.io/download-open-source/): one
desktop GCC kit of version 6.7.0 or later with Multimedia and SVG. Leave the Qt packages of the system out, because
headers of two versions must not mix. Name the kit on the
[configure command](https://doc.qt.io/qt-6/cmake-making-qt-available.html), with the version you installed:

```sh
cmake --preset pbd-linux -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.0/gcc_64"
```

Debian and later Ubuntu versions use the same list. Where the system's own Qt is 6.7.0 or later, as in Debian 13, you
can install `qt6-base-dev qt6-base-private-dev qt6-multimedia-dev qt6-svg-dev` instead of the kit.

In Ubuntu 22.04 the compiler, CMake, Qt and the Vulkan headers are all too old. Build there in the CI image: start it on
your clone and run the commands of the `native` job in [pbd-checks.yml](.github/workflows/pbd-checks.yml).

The preset calls `gcc-13` and `g++-13`. Where GCC 13 has other names, give its paths, for example
`cmake --preset pbd-linux -DCMAKE_C_COMPILER=/usr/bin/gcc -DCMAKE_CXX_COMPILER=/usr/bin/g++`.

Arch Linux:

    sudo pacman -S ffmpeg curl glew openal cmake ninja vulkan-headers qt6-base qt6-declarative qt6-multimedia qt6-svg sndio jack2 libxkbcommon-x11 base-devel git gtest

Fedora:

    sudo dnf install ffmpeg-free-devel alsa-lib-devel cmake ninja-build glew glew-devel libatomic libevdev-devel libudev-devel openal-soft-devel qt6-qtbase-devel qt6-qtbase-private-devel vulkan-devel pipewire-jack-audio-connection-kit-devel qt6-qtmultimedia-devel qt6-qtsvg-devel llvm-devel libcurl-devel libxkbcommon-x11-devel gtest-devel gmock-devel

openSUSE:

    sudo zypper install git cmake ninja libcurl-devel 'pkgconfig(libavcodec)' 'pkgconfig(libavformat)' 'pkgconfig(libavutil)' 'pkgconfig(libswresample)' 'pkgconfig(libswscale)' libasound2 libpulse-devel openal-soft-devel glew-devel zlib-devel libedit-devel vulkan-devel libudev-devel libqt6-qtbase-devel libqt6-qtmultimedia-devel libqt6-qtsvg-devel libQt6Gui-private-headers-devel libevdev-devel libsndio7_1 libjack-devel libxkbcommon-x11-devel gtest gmock

## Core target

[docs/core-target.md](docs/core-target.md) builds the core headers, an example host and the core tests without
configuring the emulator.
