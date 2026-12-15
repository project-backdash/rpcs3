# Building

## PROJECT BACKDASH

Build from a Git clone: the scripts check that upstream RPCS3 commit `47599599a4cea37f350eb0936d7c5e4de6f7bf57` is
in its history and fetch the submodules, so a ZIP download cannot build. Keep the clone apart from an installed game
and its user data.

The steps below build the player flavour. For the diagnostic flavour, configure a separate build directory with
`-DPBD_DIAGNOSTIC_BUILD=ON` (CMake) or pass `/p:PbdDiagnosticBuild=true` to MSBuild.

### Windows x64

Requirements:

- Visual Studio 2026 with the C++ x64 tools, MSBuild, CMake and Ninja. Release builds use MSVC 14.51.
- Git and Python 3 on PATH.
- About 22 GB free on the clone's drive: a 10 GiB reserve plus 12 GiB for the build.
- A clone path of at most 80 characters, such as `C:\src\pbd`, so the linker's paths stay within their limit.

```powershell
powershell -ExecutionPolicy Bypass -File tools\pbd\setup-dependencies.ps1
powershell -ExecutionPolicy Bypass -File tools\pbd\build-rpcs3.ps1 -CheckOnly
powershell -ExecutionPolicy Bypass -File tools\pbd\build-rpcs3.ps1 -Jobs 4
```

The setup script restores the archives in [dependencies.lock.json](tools/pbd/dependencies.lock.json), checks their
sizes and SHA-256 hashes, and initializes the submodules. It restores Vulkan SDK 1.4.341.1 into
`build\deps\VulkanSDK\1.4.341.1`; `-VulkanSdk <folder>` selects another. `-CheckOnly` checks the prerequisites
without building. Both scripts check free space first.

The Windows lock includes prebuilt LLVM 22.1.8, Qt 6.12.0 for MSVC, GoogleTest, 7-Zip and ccache. Setup skips
the LLVM, FAudio and Feral GameMode submodules. It puts the dependencies under `build\` and `packages\`.
The build writes `bin\rpcs3.exe` and logs under `build\pbd-logs`. See [SOURCE.md](SOURCE.md#building) to
compare a checkout with a release.

### Linux x64

Requirements: GCC and G++ 13, CMake 3.28 or newer, Ninja, Qt 6.7.0 or newer, the Vulkan headers and the
[host libraries](#linux-host-libraries). The preset builds LLVM from its submodule, which takes a while the first time.
Install the Qt GUI private headers from the same kit as Qt itself. For Qt 6.10 and later, CMake also needs
the kit's `Qt6::GuiPrivate` target.

```sh
git submodule update --init --recursive
cmake --preset pbd-linux
cmake --build --preset pbd-linux
```

The build writes `build/linux/bin/rpcs3` and the test program `build/linux/bin/rpcs3_test`.

### Tests

```powershell
.\build\lib\Release-x64\rpcs3_test.exe --gtest_filter=Pbd*
```

On Linux run `build/linux/bin/rpcs3_test --gtest_filter='Pbd*'`. The tests are listed in
`rpcs3/tests/pbd/pbd_tests.props` and `pbd_tests.cmake`. The Ranked notice tests read
`rpcs3/tests/pbd/fixtures/notices` relative to the working directory, so run from the clone root or copy that folder
beside the program. [CHECKS.md](CHECKS.md) lists the other checks.

## Linux host libraries

The preset builds SDL and uses the system FFmpeg and curl libraries. If your NVIDIA driver needs it, also install `libglvnd`.
Where GCC 13 has different program names, supply the compiler paths on the first configure command.
For example, if `gcc` and `g++` are version 13, run
`cmake --preset pbd-linux -DCMAKE_C_COMPILER=/usr/bin/gcc -DCMAKE_CXX_COMPILER=/usr/bin/g++`.

Debian and Ubuntu:

    sudo apt-get install build-essential ninja-build libasound2-dev libpulse-dev libopenal-dev libglew-dev zlib1g-dev libedit-dev libvulkan-dev libudev-dev git libevdev-dev libavcodec-dev libavformat-dev libavutil-dev libswresample-dev libswscale-dev libjack-dev libsndio-dev libcurl4-openssl-dev qt6-base-dev qt6-base-private-dev qt6-multimedia-dev qt6-svg-dev libxkbcommon-dev

On Ubuntu, `gcc-13` may come from `ppa:ubuntu-toolchain-r/test`, and a current CMake from `apt.kitware.com`.
Ubuntu 22.04 and 24.04 ship Qt versions below 6.7.0. Use the [Qt Online Installer](https://www.qt.io/download-open-source/)
to install a compatible desktop GCC kit with Multimedia and SVG. Add the kit's
[CMake prefix](https://doc.qt.io/qt-6/cmake-making-qt-available.html) to the configure command, for example
`-DCMAKE_PREFIX_PATH="$HOME/Qt/6.8.9/gcc_64"`, using your installed version.

Arch Linux:

    sudo pacman -S ffmpeg curl glew openal cmake ninja vulkan-headers qt6-base qt6-declarative qt6-multimedia qt6-svg sndio jack2 base-devel git

Fedora:

    sudo dnf install ffmpeg-free-devel alsa-lib-devel cmake ninja-build glew glew-devel libatomic libevdev-devel libudev-devel openal-soft-devel qt6-qtbase-devel qt6-qtbase-private-devel vulkan-devel pipewire-jack-audio-connection-kit-devel qt6-qtmultimedia-devel qt6-qtsvg-devel llvm-devel libcurl-devel

openSUSE:

    sudo zypper install git cmake ninja libcurl-devel 'pkgconfig(libavcodec)' 'pkgconfig(libavformat)' 'pkgconfig(libavutil)' 'pkgconfig(libswresample)' 'pkgconfig(libswscale)' libasound2 libpulse-devel openal-soft-devel glew-devel zlib-devel libedit-devel vulkan-devel libudev-devel libqt6-qtbase-devel libqt6-qtmultimedia-devel libqt6-qtsvg-devel libQt6Gui-private-headers-devel libevdev-devel libsndio7_1 libjack-devel

## Core target

[docs/core-target.md](docs/core-target.md) builds the core headers, an example host and the core tests without
configuring the emulator.
