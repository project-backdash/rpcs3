# Session boundaries

What ends a session, and why, is listed in [session-ends.md](session-ends.md).

## Setup checkpoints

Source: `rpcs3/Emu/PBD/core/session/pbd_setup_capture.h`.

A session that starts from a checkpoint needs the game's frame boundary to be the first observed address it meets. Setup's recipe asks
for the checkpoint during a pad poll, which is in the middle of a frame, and a savestate holds every thread wherever the emulator
stopped it. So the request waits. The game's main thread serves it at the next frame boundary and stays there until the state is written.

- Setup's own check of the game (the select screen, the options, the saved characters) runs at that boundary, and its record names the
  position the main thread is held at. If the check fails, nothing is saved.
- If a firmware call is open that a savestate cannot hold, the game goes on and the save is tried again at a later boundary, at most
  60 times and for at most 10 seconds. Any other refusal fails at once.
- A request belongs to the running game that made it. One process can run several games in turn, and a request that its game never
  served must not save the next one.

## Host controls

Source: `rpcs3/Emu/PBD/core/session/pbd_session_mode.h`.

Some controls act on one PC only, and would stop or change one side of a match. A session ignores them, in Practice and replays too:

- the shortcuts for pause, stop, restart, savestates, the frame limit, the Home Menu, recording, RSX capture, and the keyboard and mouse
  toggles (`session_ignores_shortcut()` in `rpcs3/rpcs3qt/pbd_game_window.cpp`)
- the PS button's Home Menu, and the pause when the window loses focus

`session_mode::active()` tests for `PBD_SESSION=1` in the current environment snapshot.
`PBD_SESSION_POLICY=direct-v1` also starts a session but does not set this flag.

## Prediction depth

Source: `rpcs3/Emu/PBD/core/peer/pbd_prediction_limit.h`.

The prediction limit is how many frames a peer may run ahead of the other's confirmed input before it waits. Normally it is the
session's bound (`PBD_PEER_MAX_PREDICTION`).

- After 60 boundaries in a row with a smoothed lead above two frames, the peer waits earlier, at
  `min(bound, max(delay + 2, ceil(one-way transit) + 2, 3))`.
- A wait at that nearer limit keeps it only while the lead is at least one frame. After 120 boundaries without such a wait the peer goes
  back to the bound.
- A correction that enters a boundary again does not count it twice.

A lasting lead is a sign that the other PC is slower, not a proof. The limit does not promise how deep a single correction is.
