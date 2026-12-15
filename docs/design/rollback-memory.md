# Memory and drawing during rollback

## Drawing during corrections

Source: `rpcs3/Emu/PBD/core/session/pbd_session_policy.h`.

Draw work that is not repeated on re-executed ticks while a round is being fought, and only then: outside the fight
(loading, the intros, a decided round, the end of the match) the same routines write what the game reads, so they run.
Each entry is here because a re-executed fight tick that leaves it out still leaves the game's state and its random
sequence as a straight run has them; the picture differs for a moment and is redrawn by the next live frame.
The list holds the layer draws and the crowd's submission, below the point where the crowd draws from the random
sequence: that draw still runs, so the sequence advances as in a straight run. The hit sparks and sprites are not
here: their draw routines also advance what a spark shows, so a re-executed tick that left them out would leave the
spark where the restored tick had it, and the player would see it start again.

## Write-fault capture

Source: `rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_capture.cpp`.

Write-fault capture observes writes through the protected guest mapping:

- Protection is applied to the base mapping only. RPCS3 keeps an unprotected alias of guest memory at
  vm::g_sudo_addr (= g_base_addr + 4 GiB) used by vm::try_access; every session restore and every preimage read goes
  through it, so the session never faults on its own pages. Writers that use the alias (RSX DMA, some HLE) stay
  uncaptured, as under per-store capture.
- The fault handler path is: handle_access_violation -> pbd_tick_write_fault -> tick_write_fault, ahead of the RSX
  handler and the guest page-fault path. Faults on pages the session did not arm fall through untouched.
- Ownership. Per-store capture only sees the owner PPU's stores. A fault does not know the storing thread's guest
  pc, but it knows the thread: the owner's first write is captured; a foreign thread's first write is recorded as a
  foreign page (the page is unprotected either way) and captured only under PBD_TICK_UNDO_ADMIT=foreign.
- PAGE_GUARD is not used: it is one-shot and does not distinguish a first write from a first read.

## Guest locks

Source: `rpcs3/Emu/PBD/emulator/rollback/pbd_correction_memory.cpp`.

The restore checks the sampled guest lwmutexes and lv2 mutex before replacing memory. It repeats a busy sample
for up to 30 ms, allowing a descheduled holder time to run; this does not bound how long a guest can hold a lock. The lwmutex control blocks are not restored, so their words are the truth, and a
lock can be held (or have a sleeper) for longer than any wait. In PEER mode the correction then proceeds
(locks_forced) with the busy locks recorded. The checkpoint write policy excludes the sampled lock spans.
Confirmed-state hashes remain the running comparison. A busy set
already forced once is not waited for again. Rolling (single emulator, a test mode) still fails closed.
