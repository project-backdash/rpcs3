# Session boundaries

## Setup checkpoints

Source: `rpcs3/Emu/PBD/core/session/pbd_setup_capture.h`.

Where a setup checkpoint holds the game.

A session started from a checkpoint requires the frame boundary to be the first observed address it meets. Setup's
recipe asks for the checkpoint during a pad poll, in the middle of a frame, and a savestate holds every thread
wherever the emulator stopped it. So the request is not served when it is made: it waits here, and the game's main
thread serves it at the next frame boundary, where it stays until the state is written.

A transient guarded-HLE refusal releases the guest and retries at a later boundary, for at most 60 attempted
boundaries or 10 seconds. Other save refusals fail immediately; a failed boundary confirmation prevents saving.
What the checkpoint promises
about the game (the select screen, the options, the saved characters) is therefore checked there, by the requester's
own check, and the record of those checks names the position the main thread is held at.

A request belongs to the running game that made it. One process can run several games in turn; a request its game
never served must not save the next one.

## Host controls

Source: `rpcs3/Emu/PBD/core/session/pbd_session_mode.h`.

`session_mode::active()` answers whether `PBD_SESSION` is exactly `1`, caching that value on its first call.
Host-control gates use this environment predicate. Session storage has a separate admission path:
`session_configuration::run()` enables it for either `direct-v1` or `PBD_SESSION=1`, subject to its lifecycle checks.
The named direct policy alone therefore does not imply that the host-control predicate is active.

Session modes share restrictions on host controls that act on one PC only: pause, savestates, restart, the frame
limit and the Home Menu. In synchronized play or recorded playback, those controls could interrupt execution,
desynchronize the games or change pacing on one side. Practice uses the same session checks.

## Prediction depth

Source: `rpcs3/Emu/PBD/core/peer/pbd_prediction_limit.h`.

How many frames a peer may run ahead of the other's confirmed input before it waits.

The normal limit is the session's configured bound. With a valid smoothed lead above two frames for 60 consecutive
boundaries, the policy selects a nearer limit: `min(bound, max(delay + 2, ceil(one-way transit) + 2, 3))`.
A wait at that limit keeps it only while the valid lead is at least one frame. After 120 boundaries without such
a wait, the policy returns to the configured bound. The boundary wrapper steps it once per index, including when
a correction re-enters that index. Sustained lead is a pacing heuristic, not proof of another PC's speed or a
guarantee about the depth of every correction.
