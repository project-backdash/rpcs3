# Diagnostic records

Optional continuous player-session observations, including raw trace copies, peer-input rows and health records,
can be dropped or disabled after output failure without changing the game's result. This does not cover required
finite verification output: the record writer calls `fail_output()` on a required row failure and reports
`output_failed` if required final output is incomplete. Output setup and shutdown can also wait for writers.
[The session contract](pbd-session-contract.md) distinguishes required final output from optional diagnostics;
[ARCHITECTURE.md](../ARCHITECTURE.md) describes ownership.

## Confirmed-row trace

Continuous peer sessions copy confirmed raw rows into a 4,096-row trace queue. Diagnostic lag drops counted copies;
it does not retain authoritative history or end play. Confirmed peer hashes still govern a peer's history retirement.
A session without a peer, such as an adopted watch, retires its history at publication.

## Peer event log

The peer event log uses a preallocated byte queue and its own disposable writer. Neither selecting local input nor
publishing health or terminal status drains this diagnostic log. Queue overflow withholds later log rows and marks
the retained log incomplete; disk failure stops the log without stopping the game. After the producer stops,
shutdown drains final rows or cancels a stalled write; the worker joins before its file and queue are destroyed.

Both hash comparisons, the one made when the other PC's hash arrives and the one deferred until this PC confirms the
tick, write a `hash_mismatch` row with both PCs' three region hashes before the mismatch bundle (`deferred` names
which). A confirmed match boundary with Start held writes a `start_skip` row per port: the decision (`masked`), the
filter's phase (`phase`, `phase_read`, `scene`) and the input-side counter the boundary is anchored to and after the
update, with whether a restart of it was accepted at entry or inside the boundary (`counter`, `counter_after`,
`counter_restart`). The anchor is the value read at entry, or 0 once a restart is accepted inside the boundary. The
rows of both PCs for one boundary show whether their filters decided apart, and whether the round's counter restart
reached them on different boundaries; they do not show whether that restart came before or after the entry read.

## Run allowance

A run's diagnostic files share five byte ceilings, 128 MiB in all (`core/session/pbd_diagnostic_file.h`). A text file
that reaches its share wraps into two tails, keeping its start and its newest rows. Four records draw on their own
reserve inside the last ceiling, so a long session's logs cannot cut the records that explain how it ended, and they
cannot spend the allowance of the other files: `session-health.snapshot`; `peer-transport.jsonl`, whose reserve is one
file's whole extent, so it wraps to the end of the run; one `mismatch-<tick>.bin`; and `freeze-probe.txt`, which takes
one record per stall and keeps the first stalls at its start and the newest in its tails.

## Timing and resource samples

`pbd_stall_metrics.h` supplies a 65,536-record nonblocking queue for full-session timing and process resource samples.
The record writer drains up to 8,192 rows per pass when session ordinary measurement is enabled, and drains the
remaining capacity on shutdown.

Per-page copy and fault/range-lock observations retain spans of at least one millisecond and measure elapsed time
without querying thread CPU counters. Whole checkpoint, update and presentation scopes retain CPU attribution;
per-boundary ticks and accepted-image points have no duration filter. Eligible long spans and points still share
the bounded queue and can be dropped on overflow or lost after output failure. Under Wine, scopes and points are
counted instead of timed. A retained per-page row has `cpu_valid=0`.

## Session health

Session health reports an advancing battle as running even when sampled inside a callback. Recovery reports waiting
immediately; otherwise one second without a newly published boundary reports waiting until progress resumes.

## Presentation timing points

Vulkan `image_present_accepted` timing points carry the proved live command boundary, session epoch (`bytes`) and
segment (`detail`). Joining that boundary to scene8/12 in the tick trace locates a VS image handed to presentation,
independently of the PPU's current boundary. This records host presentation acceptance, not monitor scan-out.
`image_present_unavailable` is diagnostic only: `bytes` names the caller thread and `detail` carries shown/live/proved
bits 0..2, command state at bits 8..15, accepted at bit16 and flip-head verification at bit17. It never counts as
a visible frame. Callback `tick_dispatch` spans carry the observed PC/stage in `bytes`/`detail`; `peer_input_wait`,
`confirmed_publication` and `set_command_read` separate peer backpressure from owner-side publication delays.

## Clock anchors

Five-second `clock_anchor` rows bracket a system-clock epoch-nanosecond sample (`bytes`) with steady
`begin_ns`/`end_ns`; readers use the midpoint and retain the bracket uncertainty when joining launcher UTC.
