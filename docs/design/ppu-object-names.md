# Compiled object names

Code: `pbd_ppu_object_name.h` and `.cpp` in `rpcs3/Emu/PBD/emulator/game/`, the object name in `ppu_initialize` and the checks in
`ppu_initialize2` (`rpcs3/Emu/Cell/PPUThread.cpp`), the probe tests in `rpcs3/Emu/Cell/PPUTranslator.cpp`, and
`--pbd-ppu-codegen` in `rpcs3/rpcs3.cpp`.

## Why

RPCS3 takes a compiled object from the cache purely by its name. A name that stays the same while the emitted code changes
makes one PC run code another PC does not: a crash, or two PCs that drift apart.

Each launch mode of the supported game emits its own function probes (a lobby set, a watcher, Practice, a match); another
title emits none. The game executable is split into objects of at least 100 KiB and 1000 functions, independently of any
probe. A probe changes only the objects whose emitted code reaches it, so an object's name lists only the probes that
reach it. With the run's complete list in every name, objects with the same code would be compiled again for each mode.

## How

An object's name carries:

- the prefix: the name revision, the ABI revision and the parts of the `ppu_thread` layout that the generated code uses;
- the run's switch for input probes (`input1-`), which every game object of a session with rollback input carries;
- the object's own probes: a hash of the probe and skippable sites the translator can test while it builds the object's
  functions (`fn<hash>-`, none when there are none), and `cp16a-` when the object holds a copy loop that JIT copy16
  compiles as one fused copy;
- the guest code hash, the settings and the CPU, as upstream.

The sites an object can test are the instructions of each function it builds and the seven-word window of a copy loop on
that fast path. The translator and the namer read the loop table from the same header.

A firmware library is relocatable. No probe reaches it, so its name is the prefix, the guest code hash, the settings and the
CPU alone. Its time-base reads always go to the fork's helper, because titles share the compiled firmware.

Before an object is written, `ppu_initialize2` makes two checks; an object that fails either is not written and the boot
stops, as for an object that fails LLVM verification:

- every probe the translator tested for and found while it built the object (an input probe slot, a function probe or
  skippable entry, at an instruction or in a copy loop's window), and every copy loop it compiled as
  one fused copy, is listed by the object's name (`first_unnamed`). A translator that tests for a probe where the namer
  does not look is caught on its first compile, before two objects with different code can share a name;
- every `pbd::ppu_import::function_probe` call in the finished module is at a site the name lists.

## Revisions

The ABI revision (`abiN` in the prefix) must change whenever emitted code changes without changing a field offset, a setting
or a tag. It names firmware objects too, so a new revision makes every player compile all of `/dev_flash/sys/external` again
on the next boot: minutes on a 4-core PC. A change that reaches only game code gets a new tag in `part_tags` instead, which
relocatable parts never carry.

The per-object probe tags identify exactly the emitted code:

- an object no probe of its run reaches (none at its instructions or in the window of a copy loop it holds) is built
  exactly as in a run without probes, which has always named it without a probe tag;
- an object whose own probes are a set S is built with probes exactly at S, as in a run whose complete lists were S;
- `cp16a-` marks only the objects that hold a copy loop head. JIT copy16 changes no other object's code, so the others
  share the name of a run without it.

Instrumented objects emit:

- a time-base read of the supported game or of firmware calls `pbd::ppu_import::read_timebase(thread, pc)` instead of
  `__get_tb`;
- the input probe materializes every live vector register before its call, so the restore inside it is followed by a true
  reload;
- a function probe calls `pbd::ppu_import::function_probe(thread, pc)` and branches on its tri-state answer before the
  instruction.

The `pbd::ppu_import` entries are the link symbols' fixed spellings; [compatibility identifiers](../compatibility-identifiers.md)
lists them.

The split revision (`split_revision` in `pbd_ppu_object_name.h`) counts changes to how the game executable is analysed into
functions (`PPUAnalyser.cpp`) and grouped into objects (the split in `ppu_initialize`). Object names follow such a change
through the guest code hash already; the identity below does not see the code, so the revision must change with either.

## The launcher's question

`rpcs3 --pbd-ppu-codegen` prints, without booting, the identity of a run with the process's environment: the prefix, the
split revision, the run's switches and the hash of the complete probe lists. Two runs with the same identity name every object
of the same game, with the same settings and CPU, alike. The launcher prepares a mode again only when its identity (or its
settings or cache folder) changed, or one of the objects its last preparation used is gone. The identity never decides which
code runs; the emulator still looks every object up by its own name.

The launcher asks once per emulator file and environment while it runs, and remembers a failed question as well, so it never
starts the emulator over and over for an answer it does not get. A question is cancelled with the preparation that asked it:
a starting game never waits for one. While an emulator that knows the question has not answered it, the launcher prepares
nothing for that environment; only an emulator without the question is counted by its file's hash.
