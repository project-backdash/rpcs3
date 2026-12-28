# PROJECT BACKDASH emulator: source

This is a modified copy of RPCS3, the open-source PlayStation 3 emulator. PROJECT BACKDASH (PBD, https://backdash.gg)
added rollback netplay, replays, spectating and Practice for one game (NPUB30009). It is not an RPCS3 project, and the
RPCS3 team does not support it. Please report problems with it to PROJECT BACKDASH, not to RPCS3.

## Changes to RPCS3

- Upstream: RPCS3 commit [`47599599a4cea37f350eb0936d7c5e4de6f7bf57`](https://github.com/RPCS3/rpcs3/commit/47599599a4cea37f350eb0936d7c5e4de6f7bf57) (2026-11-08, "atomic: Treat EPERM from the futex_waitv probe as unsupported"), unchanged,
  as the base of the fork.
- PROJECT BACKDASH changed or removed the upstream files listed at the [end of this page](#changed-upstream-files). Every
  other upstream file is as RPCS3 wrote it.
- All further files are the fork's own, except the texts and data that name their source or carry a licence of their own.
  `README.rpcs3.md` and `.github/CONTRIBUTING.rpcs3.md` are upstream's pages under new names, with their links adjusted.

These commands show the whole change and the change to one file. The comments in the code and the notes in
[docs/design](docs/design) say why it was made:

```sh
git diff 47599599a4 HEAD
git diff 47599599a4 HEAD -- <file>
```

## Building

Follow [BUILDING.md](BUILDING.md) for Windows or Linux.

A program holds the [build family](docs/pbd-build-family.md) of its source. To compare a checkout with a release, compare the
source tree in the release record with the output of `git rev-parse "HEAD^{tree}"` in a clean checkout. Rebuilding the
same tree with other tools can change the SHA-256 of the program.

## Naming

Source files, namespaces and settings of the fork use `pbd` or `PBD`. Some stored files, messages and link names keep an
older spelling, because other files and programs compare them byte for byte.
[Compatibility identifiers](docs/compatibility-identifiers.md) lists them.

## Licence

RPCS3 is free software under the GNU General Public License, version 2 (`LICENSE`, unchanged from upstream). The
PROJECT BACKDASH changes use GPL-2.0-only. Copyright © 2026 DeeSam. Contact deesam@backdash.gg.
The SDL controller database keeps its zlib notice in `rpcs3/Input/pbd_gamecontrollerdb.LICENSE`. The fonts in
`rpcs3/Emu/RSX/Overlays/PbdFonts` are under the SIL Open Font License 1.1 (`OFL-Barlow.txt`, `OFL-PBD.txt`).

## What this repository does not contain

No game, game update, firmware, licence file, save data, savestate, memory dump or checkpoint. To play you need your
own legally obtained copy of the game and your own PS3 firmware.

## Compatibility identifiers

The code refers to the game in these places above all:

- `rpcs3/Emu/PBD/core/game/pbd_supported_game.h` and `pbd_game_addresses.h` hold the title ID, the identity of the executable
  and guest addresses. SHA-256 digests of pieces of the game's code and data stand there or beside the code that needs
  them. A feature compares them with the loaded game before it turns on. When they differ it stays off, and a set or a replay
  that cannot run without it is refused.
- `rpcs3/Emu/PBD/core/customs/pbd_custom_catalogue_format.h` holds the SHA-256 digests of the costume catalogue. The
  emulator builds the catalogue from the player's own copy of the game during Setup. Without a verified catalogue, Setup and
  stock play remain available.
- `rpcs3/Emu/PBD/emulator/customs/pbd_costume_panel.h` and `rpcs3/Emu/PBD/core/customs/pbd_custom_files.h` name the fighters,
  and `rpcs3/Emu/PBD/core/match/pbd_stage_names.h` the stages, as the fork shows or files them.
- `rpcs3/Emu/PBD/core/game/pbd_hle_pinned_order.inc` fixes the numbers of RPCS3's own
  [firmware functions](docs/pbd-hle-order.md). It holds nothing of the game.

## Contact

https://backdash.gg, deesam@backdash.gg

## Changed upstream files

`M` marks a changed file and `D` a removed one. `README.md` and `.github/CONTRIBUTING.md` are now the fork's own pages. The
removed files point to RPCS3's own support, funding and issue tracker, which do not cover this fork. A CI job compares the
list with the tree. This command prints it:

```sh
git diff --name-status --no-renames --diff-filter=MD 47599599a4cea37f350eb0936d7c5e4de6f7bf57 HEAD
```

```
M	.github/CONTRIBUTING.md
D	.github/FUNDING.yml
D	.github/ISSUE_TEMPLATE/1-regression-report.yml
D	.github/ISSUE_TEMPLATE/2-bug-report.yml
D	.github/ISSUE_TEMPLATE/3-feature-request.yml
D	.github/ISSUE_TEMPLATE/4-advanced.md
D	.github/ISSUE_TEMPLATE/config.yml
M	.gitignore
M	3rdparty/CMakeLists.txt
M	3rdparty/libsdl-org/CMakeLists.txt
M	3rdparty/llvm/CMakeLists.txt
M	BUILDING.md
M	CMakeLists.txt
M	CMakePresets.json
M	README.md
M	Utilities/File.cpp
M	Utilities/File.h
M	Utilities/JITLLVM.cpp
M	Utilities/Thread.cpp
M	buildfiles/msvc/common_default.props
M	buildfiles/msvc/rpcs3_default.props
M	pre-commit.readme
M	rpcs3/CMakeLists.txt
M	rpcs3/Crypto/unpkg.cpp
M	rpcs3/Emu/Audio/AudioBackend.cpp
M	rpcs3/Emu/Audio/Cubeb/CubebBackend.cpp
M	rpcs3/Emu/Audio/Cubeb/CubebBackend.h
M	rpcs3/Emu/Audio/Null/NullAudioBackend.h
M	rpcs3/Emu/Audio/XAudio2/XAudio2Backend.cpp
M	rpcs3/Emu/Audio/XAudio2/XAudio2Backend.h
M	rpcs3/Emu/Audio/audio_utils.cpp
M	rpcs3/Emu/CMakeLists.txt
M	rpcs3/Emu/CPU/CPUThread.cpp
M	rpcs3/Emu/CPU/CPUThread.h
M	rpcs3/Emu/Cell/Modules/cellAtracXdec.cpp
M	rpcs3/Emu/Cell/Modules/cellAudio.cpp
M	rpcs3/Emu/Cell/Modules/cellDmuxPamf.cpp
M	rpcs3/Emu/Cell/Modules/cellDmuxPamf.h
M	rpcs3/Emu/Cell/Modules/cellGcmSys.cpp
M	rpcs3/Emu/Cell/Modules/cellPad.cpp
M	rpcs3/Emu/Cell/Modules/cellSaveData.cpp
M	rpcs3/Emu/Cell/PPUFunction.cpp
M	rpcs3/Emu/Cell/PPUFunction.h
M	rpcs3/Emu/Cell/PPUInterpreter.cpp
M	rpcs3/Emu/Cell/PPUModule.cpp
M	rpcs3/Emu/Cell/PPUModule.h
M	rpcs3/Emu/Cell/PPUThread.cpp
M	rpcs3/Emu/Cell/PPUThread.h
M	rpcs3/Emu/Cell/PPUTranslator.cpp
M	rpcs3/Emu/Cell/PPUTranslator.h
M	rpcs3/Emu/Cell/SPULLVMRecompiler.cpp
M	rpcs3/Emu/Cell/lv2/lv2.cpp
M	rpcs3/Emu/Cell/lv2/sys_lwmutex.cpp
M	rpcs3/Emu/Cell/lv2/sys_memory.cpp
M	rpcs3/Emu/Cell/lv2/sys_ppu_thread.cpp
M	rpcs3/Emu/Cell/lv2/sys_rsx.cpp
M	rpcs3/Emu/Cell/lv2/sys_semaphore.cpp
M	rpcs3/Emu/Cell/lv2/sys_spu.cpp
M	rpcs3/Emu/Cell/lv2/sys_time.cpp
M	rpcs3/Emu/Cell/lv2/sys_usbd.cpp
M	rpcs3/Emu/GDB.cpp
M	rpcs3/Emu/GDB.h
M	rpcs3/Emu/Memory/vm.cpp
M	rpcs3/Emu/Memory/vm.h
M	rpcs3/Emu/RSX/Common/ring_buffer_helper.h
M	rpcs3/Emu/RSX/Core/RSXCoreRenderer.cpp
M	rpcs3/Emu/RSX/Core/RSXCoreRenderer.h
M	rpcs3/Emu/RSX/Core/RSXDisplay.h
M	rpcs3/Emu/RSX/Core/RSXDisplayEngine.cpp
M	rpcs3/Emu/RSX/Core/RSXDisplayEngine.h
M	rpcs3/Emu/RSX/Core/RSXDisplayOutput.cpp
M	rpcs3/Emu/RSX/Core/RSXDisplayOutput.h
M	rpcs3/Emu/RSX/GL/GLGSRender.cpp
M	rpcs3/Emu/RSX/GL/GLGSRender.h
M	rpcs3/Emu/RSX/GL/GLOverlays.cpp
M	rpcs3/Emu/RSX/GL/GLOverlays.h
M	rpcs3/Emu/RSX/GL/GLPresent.cpp
M	rpcs3/Emu/RSX/GSFrameBase.h
M	rpcs3/Emu/RSX/NV47/HW/nv406e.cpp
M	rpcs3/Emu/RSX/Overlays/overlay_controls.cpp
M	rpcs3/Emu/RSX/Overlays/overlay_controls.h
M	rpcs3/Emu/RSX/Overlays/overlay_fonts.cpp
M	rpcs3/Emu/RSX/Overlays/overlay_fonts.h
M	rpcs3/Emu/RSX/Overlays/overlay_message.cpp
M	rpcs3/Emu/RSX/Overlays/overlay_message.h
M	rpcs3/Emu/RSX/Overlays/overlay_osk.cpp
M	rpcs3/Emu/RSX/Overlays/overlay_osk.h
M	rpcs3/Emu/RSX/Overlays/overlay_perf_metrics.cpp
M	rpcs3/Emu/RSX/Overlays/overlays.h
M	rpcs3/Emu/RSX/Program/GLSLInterpreter/VertexInterpreter.glsl
M	rpcs3/Emu/RSX/RSXFIFO.cpp
M	rpcs3/Emu/RSX/RSXFIFO.h
M	rpcs3/Emu/RSX/RSXThread.cpp
M	rpcs3/Emu/RSX/RSXThread.h
M	rpcs3/Emu/RSX/RSXZCULL.cpp
M	rpcs3/Emu/RSX/Utils/rsx_utils.cpp
M	rpcs3/Emu/RSX/Utils/rsx_utils.h
M	rpcs3/Emu/RSX/VK/VKGSRender.cpp
M	rpcs3/Emu/RSX/VK/VKGSRender.h
M	rpcs3/Emu/RSX/VK/VKOverlays.cpp
M	rpcs3/Emu/RSX/VK/VKOverlays.h
M	rpcs3/Emu/RSX/VK/VKPipelineCompiler.cpp
M	rpcs3/Emu/RSX/VK/VKPresent.cpp
M	rpcs3/Emu/RSX/VK/VKShaderInterpreter.cpp
M	rpcs3/Emu/RSX/VK/VKShaderInterpreter.h
M	rpcs3/Emu/RSX/VK/VulkanAPI.h
M	rpcs3/Emu/RSX/VK/vkutils/data_heap.cpp
M	rpcs3/Emu/RSX/VK/vkutils/device.cpp
M	rpcs3/Emu/RSX/VK/vkutils/device.h
M	rpcs3/Emu/RSX/VK/vkutils/instance.cpp
M	rpcs3/Emu/RSX/VK/vkutils/instance.h
M	rpcs3/Emu/RSX/VK/vkutils/swapchain.cpp
M	rpcs3/Emu/RSX/VK/vkutils/swapchain_core.h
M	rpcs3/Emu/RSX/rsx_cache.h
M	rpcs3/Emu/System.cpp
M	rpcs3/Emu/System.h
M	rpcs3/Emu/savestate_utils.cpp
M	rpcs3/Emu/savestate_utils.hpp
M	rpcs3/Emu/system_config.h
M	rpcs3/GLGSRender.vcxproj
M	rpcs3/Input/basic_mouse_handler.cpp
M	rpcs3/Input/ds4_pad_handler.cpp
M	rpcs3/Input/ds4_pad_handler.h
M	rpcs3/Input/dualsense_pad_handler.cpp
M	rpcs3/Input/dualsense_pad_handler.h
M	rpcs3/Input/keyboard_pad_handler.cpp
M	rpcs3/Input/pad_thread.cpp
M	rpcs3/Input/pad_thread.h
M	rpcs3/Input/sdl_instance.cpp
M	rpcs3/Input/sdl_pad_handler.cpp
M	rpcs3/Input/sdl_pad_handler.h
M	rpcs3/VKGSRender.vcxproj
M	rpcs3/VKGSRender.vcxproj.filters
M	rpcs3/emucore.vcxproj
M	rpcs3/emucore.vcxproj.filters
M	rpcs3/main.cpp
M	rpcs3/module_verifier.cpp
M	rpcs3/rpcs3.cpp
M	rpcs3/rpcs3.ico
M	rpcs3/rpcs3.rc
M	rpcs3/rpcs3.vcxproj
M	rpcs3/rpcs3.vcxproj.filters
M	rpcs3/rpcs3qt/CMakeLists.txt
M	rpcs3/rpcs3qt/gl_gs_frame.cpp
M	rpcs3/rpcs3qt/gs_frame.cpp
M	rpcs3/rpcs3qt/gs_frame.h
M	rpcs3/rpcs3qt/gui_application.cpp
M	rpcs3/rpcs3qt/gui_application.h
M	rpcs3/rpcs3qt/qt_utils.cpp
M	rpcs3/tests/rpcs3_test.vcxproj
M	rpcs3/tests/test.cpp
M	rpcs3/tests/test_dmux_pamf.cpp
M	rpcs3/util/logs.cpp
M	rpcs3/util/serialization_ext.cpp
M	rpcs3/util/serialization_ext.hpp
M	rpcs3/util/sysinfo.cpp
M	rpcs3/util/types.hpp
M	rpcs3/util/video_provider.cpp
M	rpcs3/util/video_provider.h
M	rpcs3/util/video_sink.h
```
