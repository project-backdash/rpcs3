# Battle clock after a restore

Code: `resume_correction_clock()` in
[`pbd_correction_execution.cpp`](../../rpcs3/Emu/PBD/emulator/rollback/pbd_correction_execution.cpp).

## Why

A correction at boundary T restores the entry of tick m = T - depth and resumes inside that tick.
Leaving `battle_clock.tick` at T would give the re-executed tick the discarded future's logical time.
The frame-start timestamp must belong to the tick being resumed so the game's load monitor can compare
its logical current time with a start on the same clock.

## Resuming the frame in progress

When the battle clock is enabled and anchored, `resume_correction_clock()` sets `battle_clock.tick` to the
restored entry's index and clears `frame_started`. It writes `anchor + (m + 1) * freq / 60` to the game's
frame-start timestamp; a failed write refuses the correction with `correction_frame_start_write_failed`. This write
is explicit even when the restored page contains that word. The game's frame in progress resumes after the callback,
without repeating its own frame-start write. With the battle clock disabled or unanchored, this adapter does not write the timestamp.

## First-pass, corrected and confirmed rows

Source: [`pbd_boundary_completion.cpp`](../../rpcs3/Emu/PBD/emulator/rollback/pbd_boundary_completion.cpp),
[`pbd_peer_boundary_steps.h`](../../rpcs3/Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h) and
[`pbd_rollback_session_rows.cpp`](../../rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_rows.cpp).

`complete_live_row()` withholds provisional first-pass rows from the update trace and records them as
`predicted_update` in `tick-correction.jsonl`. Nonprovisional rows call `publish_through(index + 1)`.
Corrected re-executions replace the provisional history rows and separately emit `corrected_update` journal
records. Emitting that journal record does not itself publish the row to the update trace.

At the end of a completed correction window, publication depends on the mode. A single fixed-window correction
publishes through T; rolling corrections publish through m + 1. Peer corrections publish only through the lesser
of m + 1 and the first unconfirmed row: the row's own remote input and any remote throw-break lookahead must be
confirmed. Later peer-boundary resolution advances the confirmed prefix, stopping before a mismatch that needs
another correction. An arrived prediction that matches can therefore become confirmed without re-execution.

`publish_through()` supplies that prefix to replay and lobby publication, copies newly published rows into the
optional trace queue, then releases the published watermark. The writer consumes those copies (or published
history in modes without the queue); the correction journal is a separate output path.
