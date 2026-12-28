# Loaded move-list reader

`rpcs3/Emu/PBD/core/practice/pbd_move_catalog.h` provides catalog and timing readers for the move data the player's game has
loaded; `pbd_move_readiness.h` beside it provides committed and queued move readiness. The tables they read, and the codes in
them, are in `pbd_move_data.h`.
Call it on the main game thread at an eligible Practice boundary, after the existing title,
executable and actor-pair checks. Pass the actor's move bank and base character id.
`Word(address)` and `Half(address)` read a big-endian 32-bit or 16-bit value and return it, or `~0u` on a failed read.
No function calls guest code, writes guest memory or draws a random number.

- `read_catalog(bank, character, Word, Half)` returns an optional `catalog`. Its `entries` carry
  the descriptor ordinal `id`, the `name` and `notation` the loaded data gives,
  `command_id`, the number of additional `variants`, and each descriptor's `conditions` and
  `execution` halfwords. The command ids for a row are
  `command_id` through `command_id + variants`, inclusive; every variant is validated through
  the current command map, record table and sample table. Titled rows without commands become
  `catalog.headers` category records, each with a name and the position of the following entry.
  Rows without commands and without a readable title are left out. The Practice menu shows the titles between the moves
  (`list_rows()` in `emulator/practice/pbd_dummy_move_runtime.h`).
- `read_command(bank, command_id, Word, Half)` returns an optional `command`: mapped record
  index, three header words, kind and the six-byte demonstration samples as three halfwords
  each, as the loaded data holds them; interpreting their timing/flags and
  executing the move belongs to the dummy move controller.
- `read_timing(bank, allocation, Word, Half)` returns the separate calculated timing result.
  Startup/active/recovery and standing block/hit stun are optional independently. Conditional
  scripts, unverified reaction properties, aliases and floor terminals stay unavailable.
  Advantage assumes first-active contact. Observed advantage continues to use actual action timing.
- `readiness()` and `queued_readiness()` follow the loaded commands from a committed or queued cursor, through at most eight parts.
  Their readings describe primary readiness and earlier escape routes as offsets from the move's origin.

Persist `(character, entry.id)` for a selection, never a bank address or command pointer.
Resolve it again from the currently loaded catalog after a character/costume change or restore.
The descriptor and command readers reject changed table identities and bounded-read failures;
the caller must also recheck actor/bank identity before publishing or executing a selection.
Names and commands come from the player's loaded game; no game text or command table is bundled.

Bounds: 4,096 descriptors, 65,536 command mappings, 8,192 demonstration records,
4,096 six-byte samples per command, 256 UTF-16 units per label. The timing reader retains
its own command/property bounds. Missing data returns an empty optional or unavailable fields.
