# The firmware function table of a checkpoint

## Firmware slots in savestates

RPCS3 gives each firmware function that it implements itself (HLE) a slot, and a savestate stores the raw addresses of those slots. The
slots are numbered in the order in which the functions are registered. The linker sets that order, so an unrelated change to the code can
move them, and a checkpoint would then call the wrong function.

`rpcs3/Emu/PBD/core/game/pbd_hle_pinned_order.inc` therefore fixes the slots: it holds one key for each of 3,875 slots. At boot, before a
slot is used, `pbd::hle_slots::pin()` (`rpcs3/Emu/PBD/emulator/game/pbd_hle_slots.cpp`) gives every function with a listed key its place in
the table. A listed key that the build does not register keeps an empty slot. Functions that are not in the table come after it.

Changing slot assignments can invalidate checkpoints made with the old table.

## The check at load

The emulator logs a digest of the keys in slot order (`PBD HLE slot digest`). If `PBD_HLE_ORDER_EXPECT` is supplied
and differs, the emulator logs the mismatch and exits with code 79. It tries to write `boot-refusal.json`
in `PBD_ORDINARY_OUTPUT` when that folder is set.
