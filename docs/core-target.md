# Core target

`core/CMakeLists.txt` builds `rpcs3/Emu/PBD/core` without configuring the emulator or downloading anything:

- `pbd_core` compiles every core header as the only include of its own translation unit.
- `pbd_core_example` links the headers against `core/example_host.cpp` and checks SHA-256, authentication, checkpoint
  compression, the clock and the five external functions.
- `pbd_core_tests` runs the 43 test files in `core/tests.cmake`. `-DPBD_CORE_BUILD_TESTS=OFF` skips them.

It needs a C++20 compiler, CMake 3.24, an installed zstd library, the `3rdparty/zstd/zstd` submodule for its header,
and an installed GoogleTest (found by CMake, or given with `PBD_CORE_GTEST_INCLUDE_DIR` and `PBD_CORE_GTEST_LIBRARY`).

```sh
cmake -S core -B build/core -G Ninja -DCMAKE_BUILD_TYPE=Release -DPBD_CORE_ZSTD_LIBRARY=<libzstd>
cmake --build build/core
ctest --test-dir build/core --output-on-failure
```

Warnings are errors: `/W4 /WX /permissive-` under MSVC, `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
-Werror` elsewhere. The "Core target builds" CI job runs these steps on Ubuntu 24.04.

A host supplies what core calls but does not define: `pbd::fight_tape_enabled`, `observe_fight_tape`,
`fight_tape_at`, `pbd::owner_timeline::thread_cycles` (zero when unavailable), `pbd::replay_pacing::notify_vblank`,
`pbd::platform::query`, the `mbedtls_sha256_*` functions with `mbedtls_zeroize`, and zstd. The example links the
native environment, file, diagnostic-file, host and key-pipe implementations from `platform/` and reports every
optional service unavailable. Core holds no game simulation, so this target cannot run a match.
