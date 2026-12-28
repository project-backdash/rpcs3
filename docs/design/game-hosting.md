# The game window

The launcher owns the window that the player sees. The emulator is another process and draws the game into that window or over it. This page describes
the contract between the two. None of it changes the game's state or its inputs.

On Windows the code is in `rpcs3/Emu/PBD/platform/windows/`: `pbd_game_host_window.cpp` (the window), `_input.cpp` (mouse and keys), `_pipe.cpp`
(the launcher's pipe), `_request.cpp` (the contract below), `_visibility.cpp` (where the windows are, and bringing a lost one back) and
`_screen_check.cpp` (is the picture seen; its rules are in `core/display/pbd_game_host_screen_policy.h`). On Linux it is
`platform/linux/pbd_game_host_window.cpp`. Both implement `window_host` in `platform/qt/pbd_window_host.h`.

## The contract

`PBD_GAME_HOST` holds one JSON object. Without it the emulator uses a window of its own that no launcher controls.

| Field | Meaning | Limits |
|---|---|---|
| `schema` | `pbd-game-host-1` | Must be equal |
| `hwnd` | The launcher's window, as decimal text | Windows. A root window of process `pid`, in the same Windows session |
| `pid` | The launcher's process | Not the emulator itself |
| `token` | A secret for this game | 1 to 2,147,483,647 |
| `displayMode` | `fullscreen`, `borderless` or `windowed` | Any other value is refused. Without it: `windowed` |
| `presentation` | `hosted` or `standalone` | Any other value is refused. Without it: `hosted`. Only Windows uses it |
| `surface` | `child` or `popup` | Windows. Without it, and for any other value: `child` |
| `externalOverlay` | A window for the Steam overlay | Windows, only when hosted |
| `paintedReturn` | The game waits up to 350 ms for the launcher's page before it goes | Windows |
| `screenCheck` | `hidden` makes the check below fail | Windows, diagnostic build only |
| `controlSocket` | Path of the command socket, with `{pid}` in it once | Linux only |

`platform/pbd_window_contract.cpp` reads it on both systems. A contract that cannot be used stops the start of the game.

## Where the game is drawn

| Case | Window | Owner |
|---|---|---|
| Windows, `child` | A child window inside the launcher's window | Launcher |
| Windows, `popup` | A window without a frame that covers the launcher's client area and follows it | Launcher |
| Windows, `externalOverlay` | A top-level window with its own taskbar button. The Steam overlay needs that | None |
| Windows, `standalone` | The emulator's normal window | None |
| Linux | The emulator's normal window, full screen, borderless or windowed | None |

The launcher never copies frames. On Windows the emulator's Qt window stays hidden while the game is hosted. A small thread owns the render window. Only
that thread shares the launcher's input queue, so Qt, rendering and disk work cannot hold up the launcher's input.

The hidden Qt window and the first two kinds of render window carry `WS_EX_TOOLWINDOW` and not `WS_EX_APPWINDOW`. Otherwise Windows could show one of
them as the launcher in Alt+Tab.

The native suite `PbdGameHost` checks the styles. `tools/test_qt_window_shell.ps1` creates real Qt windows and dialogs and checks that Qt keeps
them when it changes a style or makes the window anew.

## Showing and hiding

- The render window starts hidden. `game` shows it, once the first frame exists and the game may be seen. `launcher` hides it and its sound.
- When it appears, the game takes the keyboard if the launcher is in front. If another program is in front, a `child` or `externalOverlay` window comes
  to the front. After that the focus follows Windows' own changes of the front window. Nothing takes it back on a timer.
- A `popup` window takes the keyboard back only when no drag, resize or menu of the launcher is under way.
- If the launcher's window or process is gone, the game ends. No timeout ends a game because the launcher is slow.
- At shutdown the game returns the front to the launcher before it waits for its own threads. The render window lives until the renderer has let go of
  it.
- A hosted game keeps no playtime statistics.

## Is the picture seen?

On some PCs a child window can be placed under the launcher's own page: the game runs and nobody sees it. So the window thread looks at the screen after
each show.

1. It asks the renderer for the colours of the next presented image at 16 points, the centres of a 4 by 4 grid.
2. It copies the same points of the desktop. A point counts only where the window under it is the game's or the launcher's. If the image has another
   size than the window, the points are read twice: once for an image at its own size and once for a stretched one.
3. It compares the two with each other, with the desktop just before the show and with earlier samples.

The colours stay in memory. The log gets the 16 colours with the result. No picture is stored or sent.

| Result | Meaning |
|---|---|
| `confirmed` | At least 4 points show the game's colours |
| `launcher_background` | At least 10 points show the background of the launcher's window |
| `launcher_unchanged` | The screen still shows what it showed before the game |
| `frozen` | The screen stays the same while the game's image changes |
| `undecided` | No proof either way |

The first sample comes 300 ms after the show, then one every 500 ms. After 6.5 seconds without proof the check passes and looks on every two seconds for
20 seconds more. It waits while the player is in another program. `launcher_background`, `launcher_unchanged` and `frozen` move a child window out of
the launcher into a `popup`. In a window of its own the check only writes to the log.

Shift+F11 is the player's own way out. It moves a child window into a `popup`. In a `popup` it asks the launcher to offer another way.

## Commands

The launcher sends one request per connection: `PBD1 <token> <command>` and a line feed, at most 127 bytes. The answer is one line. Then the launcher
sends `ACK`. Each step has one second.

- Windows: the pipe `\\.\pipe\PBD-game-control-<pid of the game>`. Only the user that runs the game can open it, and it refuses connections
  from other PCs.
- Linux: the socket of the contract. Its folder must belong to the user with rights 0700.

| Command | Effect |
|---|---|
| `game` | Show the game |
| `launcher` | Hide the game |
| `resize` | Follow the launcher's size and monitor |
| `visible` | Say whether the player sees the game |
| `recover` | Bring a lost or minimised window back. Refused before the first frame |
| `escape` | Press and release Escape in the game |
| `audio <0-100> <0 or 1> <revision>` | Volume and mute |
| `strip <choice> <revision>` | When Practice's challenge list shows: `always`, `fade-3`, `fade-5`, `fade-10` or `hide` |
| `close` | Close the game the ordinary way |

| Answer | Meaning |
|---|---|
| `OK` | Accepted. For `close` this means queued, not ended. For `visible` it means seen |
| `NO` | Not seen yet |
| `NO FRONT` | Not seen yet, and the player is in front of it |
| `NO PENDING` | Windows: in a window of its own, in front, and the check has not decided |
| `NO READY`, `NO READY FRONT`, `NO READY MIN`, `NO MINIMIZED` | Linux: whether a frame is ready, and whether the window is in front or minimised |
| `ERR` | A wrong token, an unknown command or one that is not possible now |

On Windows the game also posts messages to the launcher's window: `WM_APP + 0x42` with the token. The low byte says what happened (`host_notice` in
`pbd_game_host_window.h`). Notices about one game carry its process ID above that byte, so the launcher can drop those of an older game.

## Keyboard

Key messages of a child window wait whenever the launcher is busy. So the game reads the keyboard as raw input, on a thread with a queue of its own
(`platform/windows/pbd_raw_keyboard.h`).

- A report reaches the game only while the render window is shown, has the focus and is in front.
- Each report becomes the same Qt key event that a window message would give, with the same key and scan code.
- When the focus goes, every key that is down is released. The next report without focus does the same, because Windows hides key releases while its
  secure desktop is up.
- F11 and Alt+F4 stay with the render window. It drops all other key messages.
- Raw input belongs to the whole process. If another part takes the keyboard, the thread sees it within 250 ms and the window's messages are used again,
  also for the keys that play.
- With `externalOverlay` the game uses window messages, because the overlay must get them first.

## How frames and keys travel

`game-presentation.jsonl` in the folder of the run says how frames and keys reached the game. The launcher's summary of a run reads it. The folder is
`PBD_TICK_PROBE_OUTPUT`, and only with `PBD_TICK_PROBE_PAGES` set and both absolute. A writer thread appends the rows.

| Row | Fields | Written |
|---|---|---|
| `present` | `hosted`, `flip_model`, `present_mode` (the number of the `VkPresentModeKHR`) | With the first swap chain, then at each change |
| `keyboard` | `raw` | At the start, and when raw input is lost |
