# The firmware function table of a checkpoint

## Why

RPCS3 gives each firmware function that it implements itself (HLE) a slot, and a savestate stores the raw addresses of those slots. The
slots are numbered in the order in which the functions are registered. The linker sets that order, so an unrelated change to the code can
move them, and a checkpoint would then call the wrong function.

`rpcs3/Emu/PBD/core/game/pbd_hle_pinned_order.inc` therefore fixes the slots: it holds one key for each of 3,875 slots. At boot, before a
slot is used, `pbd::hle_slots::pin()` (`rpcs3/Emu/PBD/emulator/game/pbd_hle_slots.cpp`) gives every function with a listed key its place in
the table. A listed key that the build does not register keeps an empty slot. Functions that are not in the table come after it.

The table is the order in which an early build of the fork happened to register its functions. No tool makes it again. Its lines must
not change, or no checkpoint that players have would load any more.

## The check at load

The emulator logs a digest over all keys in slot order (`PBD HLE slot digest`). The record that the launcher keeps with a checkpoint has the
digest of the build that made it, and the launcher passes it as `PBD_HLE_ORDER_EXPECT`. If the running table has another digest, the
emulator writes `boot-refusal.json` and exits with code 79 before the checkpoint runs.
