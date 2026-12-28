# Core target

`core/CMakeLists.txt` builds `rpcs3/Emu/PBD/core` without configuring the emulator or downloading anything.

- `pbd_core` compiles every core header as the only include of its own translation unit.
- `pbd_example_host` compiles core's source files together with `core/example_host.cpp`, a host that offers no service.
- `pbd_core_example` links the headers against that host and checks SHA-256, authentication, checkpoint compression, the
  clock and host calls.
- `pbd_core_tests` runs the suites listed in `core/tests.cmake`.
- `pbd_fuzz_peer`, `pbd_fuzz_replay`, `pbd_fuzz_spectator` and `pbd_fuzz_text` hand the readers of other people's data any
  bytes. In a normal build each reads the inputs that `pbd_fuzz_seeds` writes, as a test. See "Fuzzing" below.
- `pbd_timestamp_test` starts once for each setting of the battle clock and checks how it is read.

`-DPBD_CORE_BUILD_TESTS=OFF` builds the library and example without the test programs.

It needs a C++20 compiler, CMake 3.24, an installed zstd library, the `3rdparty/zstd/zstd` submodule for its header,
and an installed GoogleTest (found by CMake, or given with `PBD_CORE_GTEST_INCLUDE_DIR` and `PBD_CORE_GTEST_LIBRARY`).

```sh
cmake -S core -B build/core -G Ninja -DCMAKE_BUILD_TYPE=Release -DPBD_CORE_ZSTD_LIBRARY=<libzstd>
cmake --build build/core
ctest --test-dir build/core --output-on-failure --no-tests=error
```

Warnings are errors: `/W4 /WX /permissive-` under MSVC, `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
-Werror` elsewhere. The "Core target builds" CI job runs these steps on Ubuntu 24.04. A second workflow,
`pbd-memory-checks.yml`, runs them again with the address and undefined behaviour checkers, and once more with the thread
checker.

## Fuzzing

Clang's fuzzer makes up inputs that reach new code, starting from the seeds, until a target reads outside its memory or
breaks one of its rules:

```sh
cmake -S core -B build/fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ -DPBD_CORE_FUZZER=ON \
  -DCMAKE_CXX_FLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all"
cmake --build build/fuzz
build/fuzz/pbd_fuzz_seeds build/seeds
mkdir -p build/found
build/fuzz/pbd_fuzz_peer -max_total_time=600 build/found build/seeds/peer
```

It writes a broken input to a file, and the same target run with only that file repeats the fault. CI fuzzes every target
once a week. A new reader of something another PC wrote belongs in one of the four targets, in `core/fuzz`.

A host supplies what core calls but does not define: `pbd::fight_tape_enabled`, `observe_fight_tape`,
`fight_tape_at`, `pbd::replay_pacing::notify_vblank`, `pbd::platform::query`, the `mbedtls_sha256_*` functions with
`mbedtls_zeroize`, and zstd. The example links the native environment, file, diagnostic-file, host and key-pipe
implementations from `platform/` and reports every optional service unavailable. Core holds no game simulation, so this
target cannot run a match.
