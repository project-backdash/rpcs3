# Windows dependencies

Sites in the fork's production code, and in the lines it adds to upstream files, that use a Windows header, call, type or SDK constant. Several symbols on one line count as one site. Regenerate with `python tools/pbd_platform_dependencies.py`.

| Area | Directory | Sites | Why it stays native |
|---|---|---|---|
| Environment | `rpcs3/Emu/PBD/platform` | 2 | Wide CRT environment reads and writes keep Unicode values exact. |
| Files | `rpcs3/Emu/PBD/platform` | 55 | Exclusive publication, sharing, write-through replacement and partial-I/O results differ from `fs::file`. |
| Peer sockets and key pipe | `rpcs3/Emu/PBD/platform` | 20 | Socket ownership, startup order, arrival timestamps and bounded stop are part of the peer protocol. |
| Peer sockets and key pipe | `rpcs3/Emu/PBD/platform/windows` | 17 |  |
| Clips | `rpcs3/Emu/PBD/platform/display` | 174 | Hardware encoding, device surfaces and hot-key ownership have no upstream service. |
| Clips | `rpcs3/Emu/PBD/platform/qt` | 15 |  |
| Clips | `rpcs3/Emu/PBD/platform/windows` | 92 |  |
| Audio identity | `rpcs3/Emu/PBD/platform/windows` | 37 | Mixer grouping and endpoint names come from the Windows audio session API. |
| Host | `rpcs3/Emu/PBD/platform` | 47 | Host detection, CPU accounting and page-protection faults have no upstream equivalent. |
| Window and input | `rpcs3/Emu/PBD/platform/input` | 26 | Window parenting, raw keyboard, layout and lifetime need more than Qt and SDL expose. |
| Window and input | `rpcs3/Emu/PBD/platform/qt` | 71 |  |
| Window and input | `rpcs3/Emu/PBD/platform/windows` | 436 |  |
| Other PBD code | `rpcs3/Emu/PBD/platform` | 19 | Small native helpers: socket errors, parent-process watch, setup exit and Qt shell window flags. |
| Other PBD code | `rpcs3/Emu/PBD/platform/windows` | 7 |  |
| Other PBD code | `rpcs3/rpcs3qt` | 4 |  |
| Upstream integration | `rpcs3` | 9 | Lines the fork adds to upstream files, each behind its platform guard. |
| Upstream integration | `rpcs3/Emu` | 5 |  |
| Upstream integration | `rpcs3/Emu/Audio/XAudio2` | 1 |  |
| Upstream integration | `rpcs3/Emu/Cell` | 1 |  |
| Upstream integration | `rpcs3/Emu/RSX/VK` | 13 |  |
| Upstream integration | `rpcs3/rpcs3qt` | 1 |  |
| Total | | 1052 | |
