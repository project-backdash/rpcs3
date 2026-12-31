# Porting the rollback layer

Start with [one late input](rollback.md). The [standalone example](../core/example_host.cpp) replays a late
input on two pages of memory. A port supplies the game execution, state and services below. See the
[core target](core-target.md#host-interface) for the calls.

## Finding the changes

[SOURCE.md](../SOURCE.md#changed-upstream-files) lists modified and deleted files, including build files.
From the repository root these commands also show new files beside upstream code, and dependencies in the
opposite direction. The last command lists explicit includes and misses types brought in by other headers.

```sh
git diff --name-only --no-renames --diff-filter=A 47599599a4 HEAD -- Utilities rpcs3 ':(exclude)rpcs3/Emu/PBD/**' ':(exclude)rpcs3/tests/**'
git grep -n -E '^#include "(Emu/|Input/|Utilities/|Crypto/|util/|Loader/|rpcs3qt/)' -- rpcs3/Emu/PBD | grep -v '"Emu/PBD/'
```

## Updating RPCS3

Paths in the table start at `rpcs3/` unless linked. Check both the interpreter and the translated path.
Some [changes outside the session](../ARCHITECTURE.md#layout) affect unrelated titles.

| Boundary | What to follow across an update |
|---|---|
| Launch and stop | `rpcs3.cpp`, `main.cpp`, `rpcs3qt/gui_application.cpp` and [System.cpp](../rpcs3/Emu/System.cpp) handle boot, title selection and shutdown. Check savestate identity and load restrictions alongside `Emu/savestate_utils.cpp`. |
| Guest execution | `Emu/Cell/PPUModule.cpp` and `PPUFunction.cpp` establish the layout and [HLE order](pbd-hle-order.md). Follow `ppu_pbd_update` in [PPUThread.cpp](../rpcs3/Emu/Cell/PPUThread.cpp), `PPUInterpreter.cpp` and `PPUTranslator.cpp` for frame hooks, clock reads and stores. Revisit [object names](design/ppu-object-names.md) before changing thread layout or generated code. |
| State and time | [Guest reads](../rpcs3/Emu/PBD/emulator/game/pbd_guest_memory.h) use big-endian fields. [vm.cpp](../rpcs3/Emu/Memory/vm.cpp) handles mapped ranges and checkpoint copies. [Thread.cpp](../Utilities/Thread.cpp) handles host faults. Check stores through writable aliases, including cache-line clears. Follow `Emu/Cell/lv2/` for the clock, locks, memory and thread lifetimes. |
| Input | [Pad session](../rpcs3/Input/pbd_pad_session.cpp), `Input/pad_thread.cpp` and the device handlers take local samples. `Emu/Cell/Modules/cellPad.cpp` and [pad reads](../rpcs3/Emu/Cell/Modules/pbd_pad_read.cpp) supply the guest. A repeated tick must see its recorded inputs. |
| Display | `cellGcmSys.cpp`, `sys_rsx.cpp`, [FIFO and flip tags](../rpcs3/Emu/RSX/pbd_rsx_thread.cpp) and `RSXDisplayEngine.cpp` connect a buffer to a presented frame. `RSXThread.cpp` also supplies replay pacing. Preserve report writes and the exclusions in [rollback memory](design/rollback-memory.md). |
| Rendering | `Emu/RSX/GL/GLPresent.cpp` and [Vulkan presentation](../rpcs3/Emu/RSX/VK/pbd_present.cpp) depend on the backend's image lifetime and readback. Check the overlay uploads on both. Vulkan also has its own swapchain recovery, depth format and shader interpreter caches. |
| Window and audio | [Game window](../rpcs3/rpcs3qt/pbd_game_window.cpp), `rpcs3qt/gs_frame.cpp`, `util/pbd_clips.h` and `Emu/RSX/Overlays/pbd/` connect Qt, clips and menus. Check `cellAudio.cpp`, `Emu/Audio/AudioBackend.cpp`, Cubeb and XAudio2 for sound and device changes. |

## A different host

- Identify the loaded executable by title and image hash using the
  [profile catalogue](../rpcs3/Emu/PBD/core/game/pbd_executable_profile.h). Refuse unknown revisions before using
  fixed addresses. The example host moves the controller mapping pointer in a private test catalogue
  and checks that the retail profile cannot read it there. For selection, supply verified tables and a reader that returns an optional
  [observation](../rpcs3/Emu/PBD/core/match/pbd_select_steering.h) per side. Use one
  [observation_pass](../rpcs3/Emu/PBD/core/match/pbd_selection_reader.h) per input sample. Read the applied
  fighters, stage and round count from battle state before handing control back to the player.
- Stop at a reproducible tick boundary. Save the owner's registers, static pages and any host state that affects
  execution. Journal other pages before their first write. On correction, restore the checkpoint, then run the
  affected ticks with the corrected inputs and recorded clock values. Keep repeated sound and pictures from
  reaching the player twice.
- [Platform services](platform-dependencies.md) are selected in [pbd_host.cpp](../rpcs3/Emu/PBD/platform/pbd_host.cpp).
  The default macOS branch reports all seven unavailable. A port needs a key channel, peer routing and launcher
  lifecycle support. Check the OS guards in session setup, peer send and receive, and the CMake source lists in
  `Emu/` and `rpcs3qt/` as well as `platform/`. Replacing the window alone leaves those guards in place.
- [Undo capture](../rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_configure.cpp) requires 4 KiB host pages
  for corrections and fast replay takeover. The [page protection check](../rpcs3/Emu/PBD/core/rollback/pbd_undo_restore.h)
  rejects other sizes with `undo_host_page_size` before arming capture. Before releasing a larger page, save all affected guest pages and
  account for writes through aliases. A change to the guest memory map during correction is logged and play continues.
- The Linux preset targets LLVM X86. With automatic CPU selection, AVX2 and FMA3, [JITLLVM.cpp](../Utilities/JITLLVM.cpp)
  chooses `haswell` for this title to keep arithmetic paths consistent. The ordinary checkpoint copy works without
  x64 streaming stores. That says nothing about agreement between CPUs. Compare confirmed state across machines
  and test old recordings before treating a new target as compatible.
