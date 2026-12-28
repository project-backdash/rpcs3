# Windows and Linux services

What the fork takes from the operating system itself, because RPCS3, Qt and SDL have nothing that does it. The files are under
`rpcs3/Emu/PBD/platform/`, and the rest of the fork calls them through headers without system types. `tools/pbd_check_core.py` finds
a Windows header or function anywhere else in the fork's files, and in new lines of upstream's.

| Service | Files | Windows | Linux | Why it is the fork's own |
|---|---|---|---|---|
| Environment | `pbd_environment.cpp` | Wide functions of the C runtime | `getenv`, `setenv` | Switches hold paths with any character |
| Files | `pbd_file_host.cpp`, `pbd_diagnostic_file.cpp` | Win32 files | POSIX files | A reader sees a whole file or none; a writer learns how much was written |
| Peer sockets | `pbd_socket.h`, `pbd_peer_endpoint.h`, `pbd_peer_local_route.h`, `pbd_peer_socket_setup.cpp` | Winsock | BSD sockets | Arrival times and a quick stop belong to the peer protocol |
| Key of a set | `pbd_peer_key_pipe.cpp`, `linux/pbd_peer_key_transport.h` | Named pipe | Unix socket | The key must not pass through a file or the command line |
| Pads | `input/` | SDL | SDL | The launcher's layout, and the stream of the pads for the launcher |
| Keyboard | `windows/pbd_raw_keyboard.h`, `linux/pbd_keyboard.h` | Raw input on a thread of its own | Qt's key events | A key must not wait for the window's messages |
| Game window | `qt/`, `windows/pbd_game_host_*`, `windows/pbd_present_window.h`, `linux/pbd_game_host_window.cpp`, `linux/pbd_host_channel.cpp` | Inside the launcher's window, commands over a named pipe | A window of its own, commands over a Unix socket | [game-hosting.md](design/game-hosting.md) |
| Clips | `display/`, `windows/pbd_clip_*` | Media Foundation with the graphics card's encoder | None | RPCS3's recorder cannot save what has just been played |
| Volume mixer | `windows/pbd_audio_session_identity.cpp` | Name, icon and group of the game's sound | None | The audio libraries do not set them |
| Host | `pbd_host.cpp`, `pbd_host_metrics.cpp`, `pbd_process_watch.h`, `pbd_setup_exit.h`, `windows/pbd_background_speed.h`, `linux/pbd_parent_watch.cpp` | Wine detection, the processor time and memory in use, full speed in the background, an end that a driver cannot hold up, the launcher's end | The launcher's end | RPCS3 has no such functions |

`rpcs3.cpp`, `module_verifier.cpp`, `Emu/GDB.cpp` and `Emu/System.cpp` have a few lines of the fork that call Windows inside `_WIN32`, as
upstream's own lines there do.
