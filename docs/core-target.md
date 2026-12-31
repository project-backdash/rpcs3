# Core target

`core/CMakeLists.txt` builds `rpcs3/Emu/PBD/core` without configuring the emulator or downloading anything.

- `pbd_core` compiles every core header as the only include of its own translation unit.
- `pbd_example_host` combines core sources, platform services and the in-memory host in `core/example_host.cpp`.
- `pbd_core_example` links the headers against that host and checks SHA-256, authentication, checkpoint compression, the
  clock and host calls. It rejects an unknown title or revision and compares a corrected run with an on-time
  run, including both memory pages and the owner's tick.
- `pbd_core_tests` runs the suites listed in [core/tests.cmake](../core/tests.cmake), including checks of the
  host counters against the operating system's clock.
- `pbd_fuzz_peer`, `pbd_fuzz_link`, `pbd_fuzz_replay`, `pbd_fuzz_viewer`, `pbd_fuzz_spectator` and `pbd_fuzz_text` hand the
  readers of other people's data any bytes. In a normal build each reads the inputs that `pbd_fuzz_seeds` writes, as a test.
  See "Fuzzing" below.
- `pbd_timestamp_test` starts once for each setting of the battle clock and checks how it is read.

`-DPBD_CORE_BUILD_TESTS=OFF` builds the library and example without the test programs.

Run the commands below from the repository root with a C++20 compiler, CMake 3.24 or newer, Ninja and an installed zstd library.
The first command fetches the zstd headers if missing. The remaining steps can run offline.
Tests are on by default and need GoogleTest. If CMake cannot find it, set `PBD_CORE_GTEST_INCLUDE_DIR` and `PBD_CORE_GTEST_LIBRARY`.

```sh
git submodule update --init -- 3rdparty/zstd/zstd
cmake -S core -B build/core -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/core
ctest --test-dir build/core --output-on-failure --no-tests=error
```

If CMake cannot find zstd, add `-DPBD_CORE_ZSTD_LIBRARY=/path/to/libzstd.so` to the configure command
with the path to the installed library.

Warnings are errors with `/W4 /WX /permissive-` under MSVC, `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
-Werror` elsewhere. The "Core target builds" CI job runs these steps on Ubuntu 24.04. A second workflow,
`pbd-memory-checks.yml`, runs them again with the address and undefined behaviour checkers, and once more with the thread
checker.

## Fuzzing

Clang's fuzzer explores inputs until it finds a fault, reaches a limit or is stopped. This run allows 600 seconds.

```sh
cmake -S core -B build/fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++ -DPBD_CORE_FUZZER=ON \
  -DCMAKE_CXX_FLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all"
cmake --build build/fuzz --target pbd_fuzz_seeds pbd_fuzz_peer
build/fuzz/pbd_fuzz_seeds build/seeds
mkdir -p build/found
build/fuzz/pbd_fuzz_peer -max_total_time=600 build/found build/seeds/peer
```

Run the same target with a saved input to try to reproduce a fault. CI fuzzes each target weekly.
Add readers of peer data to the targets in `core/fuzz`.

| Target | Its bytes become |
| --- | --- |
| `peer` | one packet |
| `link` | a match with an opponent who signs whatever it likes: messages, waits, segments and changes of the route |
| `replay` | a replay file |
| `viewer` | a replay file and what its viewer presses |
| `spectator` | the control and input files of a watched set, also one joined at a later game |
| `text` | one text or word that another player, a friend, a chat author or the lobby service can influence |

## Host interface

For [checkpoint application](../rpcs3/Emu/PBD/core/rollback/pbd_apply_checkpoint.h), bind the saved state and
live machine to a host object and call `pbd::checkpoint::apply(host, options, result)`. Supply these methods
directly on the object. Core calls them in order and the host owns the page loops and storage.

| Methods | Host responsibility |
|---|---|
| `lock_sound`, `sound_history_ok`, `unlock_sound` | Exclude new claims, check that the rewind is safe and release the lock. The first two return success. |
| `rewind(write)` | Run the callable synchronously once, suspending guest workers if needed. |
| `count_picture`, `cancel_picture` | Return whether a presentation restore was counted. Undo that count if a write fails. |
| `undo`, `write_pages` | Apply the journal, then the static pages. Respect exclusions and return success from each. |
| `read_pages`, `write_owner` | Return whether the restored bytes match outside exclusions. Restore the owner's registers even after a strict mismatch. |

A failed apply with `result.started` set can leave memory changed. The host must handle that case before resuming.
The [example](../core/example_host.cpp) supplies its own tick function. A real engine supplies its own
[execution and capture](porting.md#a-different-host).

To link the complete example, provide `pbd::fight_tape_enabled`, `observe_fight_tape`, `fight_tape_at`,
`pbd::replay_pacing::notify_vblank`, `pbd::platform::query`, the `mbedtls_sha256_*` functions, `mbedtls_zeroize`
and zstd. The example links the environment, file, diagnostic-file, host, host-metrics and key-pipe implementations
from `platform/` and reports all optional services unavailable.
