# Known debt

One line per open item. [CHECKS.md](CHECKS.md) lists what CI runs.

## Code

- Old replays must keep playing, so persisted names stay: the `draft` schema names and required-false status
  markers in replay and capsule records, JIT and import names, the cache key, file headers, wire magics, JSON schemas,
  the GDB feature and the checkpoint compatibility key ([compatibility-identifiers.md](docs/compatibility-identifiers.md)).
- Test fixtures reach private state through friends in `pbd_practice_state.h`, `pbd_direct_match.h`,
  `pbd_input_live.h` and `System.h`.
- The settings menu, session wait, versus input and notices exchange state through one struct per header instead of
  references passed through upstream Qt, pad and RSX code.
- The upstream diff carries the `GDB.cpp` status-code rewrite and a PBD block inside `VKPresent.cpp`.
- Practice spans many small files around a large state struct with duplicated fields.
- The launcher still sets `PBD_PEER_BALANCE=1`, `PBD_PEER_USE_ARRIVED=1`, `PBD_PEER_LEARN_ENDPOINT=1` and
  `PBD_PEER_WAIT_MS=10`; they become constants once it stops.
- Core rules still read the game's guest addresses and RPCS3 checkpoint formats.
- CI runs no sanitizer build.
- Mixed-resolution matches are untested.

## Platforms

- Linux play, and Windows-versus-Linux matches, are not released yet.
- Linux has no raw keyboard, clip encoding or audio identity, and no Windows-style counter or process metrics.
- Platform `#if` blocks remain outside `platform/`: `pbd_frame_presentation.h`, `pbd_present_identity.h`,
  `pbd_input_live.h`, `pbd_lobby_command_steps.h`, `hid_pad_handler.cpp`, `main_window.cpp` and the peer socket
  `.inc` files.
- macOS has no PBD build: it needs key delivery, endpoint and route selection, process, window and input
  integration, and packaging.
