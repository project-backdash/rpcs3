# Battle clock after a restore

Code: `correction_steps::resume_clock()` in
[`pbd_correction_execution.cpp`](../../rpcs3/Emu/PBD/emulator/rollback/pbd_correction_execution.cpp).
The battle clock is the logical time the game reads during a session: 1/60 second for each tick.

## Why

A correction at boundary T restores the entry of tick m = T - depth and resumes inside that tick.
Leaving the clock at tick T would give the re-executed tick the discarded future's logical time.
The frame-start timestamp must belong to the tick being resumed so the game's load monitor can compare
its logical current time with a start on the same clock.

## Resuming the frame in progress

When the battle clock is enabled and anchored, `correction_steps::resume_clock()` begins the restored entry's tick again
(`battle_clock_state::begin_tick()`). It writes `anchor + (m + 1) * freq / 60` to the game's
frame-start timestamp; a failed write refuses the correction with `correction_frame_start_write_failed`. This write
is explicit even when the restored page contains that word. The game's frame in progress resumes after the callback,
without repeating its own frame-start write. Without an anchored battle clock the timestamp is left alone.

## First-pass, corrected and confirmed rows

Source: [`pbd_boundary_completion.cpp`](../../rpcs3/Emu/PBD/emulator/rollback/pbd_boundary_completion.cpp),
[`pbd_peer_boundary_steps.cpp`](../../rpcs3/Emu/PBD/emulator/peer/pbd_peer_boundary_steps.cpp) and
[`pbd_confirmed_rows.cpp`](../../rpcs3/Emu/PBD/emulator/rollback/pbd_confirmed_rows.cpp).

`complete_live_row()` does not publish a row that ran with a predicted input. Every other row calls
`publish_through(index + 1)`. The corrected execution replaces the provisional rows before they are published.
Measured sessions also record `predicted_update` and `corrected_update` in `tick-correction.jsonl`.
The launcher sets `PBD_MEASUREMENT=0` for players. Their games keep the same publication
order, live timing and correction rows, and write neither of those two per-frame records.

When a correction between two peers has finished, rows are published up to m + 1 or up to the first row that is not yet
confirmed, whichever comes first. A row is confirmed once the other player's input for it has arrived, with any input that
the throw-break rule reads ahead. The following boundaries publish further rows as they are confirmed and stop before a
row that needs another correction. A prediction that turns out right is therefore confirmed without a re-execution.
A correction without a peer publishes through T; a diagnostic run that delays its own input ledger publishes through m + 1.

`publish_through()` hands the new rows to the replay recorder and to the lobby, copies them into the trace queue when there is
one, and then moves the published mark. The correction journal is written separately.
