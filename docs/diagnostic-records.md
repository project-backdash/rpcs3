# Diagnostic records

Files the emulator writes to explain a session afterwards. None of them can change what the game does. For a player's game all of them may lose
rows or stop, and the game goes on. A test run with a fixed number of steps is different: there a row that cannot be written ends the run with
`output_failed`.

The files that tell the launcher how a session ended are in [the session contract](pbd-session-contract.md). Which thread writes what is in
[ARCHITECTURE.md](../ARCHITECTURE.md#threads).

## Files

| File | Content | Where |
| --- | --- | --- |
| `update-inputs.jsonl`, `tick-boundary.jsonl` | Every confirmed step: inputs, counters, checks | Folder of `PBD_UPDATE_TRACE` |
| `peer-transport.jsonl` | Events of the connection | same |
| `tick-correction.jsonl` | Corrections | same |
| `match-summaries.jsonl` | Game summaries, best effort | same |
| `session-health.jsonl`, `session-health.snapshot` | How the session is doing now | same |
| `session-input-policy.json` | Totals of the input filters, written at the end | same |
| `mismatch-<tick>.bin` | Local fight state around a terminal mismatch. Compare the files from both PCs | same |
| `freeze-probe.txt` | What the emulator was doing when the game stood still | same |
| `atrac-failure.jsonl` | Up to four ATRAC decoder errors, see below | same |
| `replay-control.jsonl` | Pause, speed, rewind and takeover in a replay | same |
| `practice-inputs.jsonl`, `practice-dummy.jsonl`, `practice-rewind.jsonl` | Inputs, recordings and restarts in Practice | `PBD_TICK_PROBE_OUTPUT` |
| `game-presentation.jsonl` | How frames and keys reached the game, see [game-hosting.md](design/game-hosting.md#frame-and-input-delivery) | `PBD_TICK_PROBE_OUTPUT`, only in Practice |
| `stall-metrics.csv` | Times of long operations | Folder of `PBD_ORDINARY_OUTPUT` |

`PBD_MEASUREMENT=0`, which the launcher sets for every game a player starts, leaves out what only test runs read: `stall-metrics.csv`, the frame
times that `PBD_ORDINARY_OUTPUT` asks for outside a session, the rows for each predicted and repeated step, and the pause that
`PBD_TICK_HOLD_INDEX` asks a diagnostic build for.

## Size limits

Writers using `core/session/pbd_diagnostic_budget.h` share 128 MiB per player run. Match summaries are separate.
Rotating text logs keep the start and alternate between `.tail.0` and `.tail.1`. Failed writes can leave gaps.

Four records have a reserve of their own, so other files cannot use up their space: `session-health.snapshot`, `peer-transport.jsonl`, one
`mismatch-<tick>.bin` and `freeze-probe.txt`.

## Confirmed steps

A session copies every confirmed step into a queue of 4,096 rows. When the disk is too slow, rows are dropped and counted; the game does not
wait. The count is `rawTraceDropped` in the status files.

## Connection events

`peer-transport.jsonl` has its own queue of 4 MiB and its own writer. When the queue is full, later rows are left out and the file is marked
incomplete. These kinds of rows need an explanation:

| `type` | Written when | Fields |
| --- | --- | --- |
| `hash_mismatch` | A difference between the two games lasted long enough to end the set; the row gives its first confirmed step | The three checksums of both games. `deferred`: this game confirmed the step last. |
| `session_barrier` | Both games start the next scene | `ended_compared`, `ended_missing`: of the scene that ended, see below |
| `peer_end` | A test run with a set number of steps has played the last one. A player's session never writes it. | `states_compared`, `states_missing`: of the whole session, see below |
| `start_skip` | A confirmed step in which a player holds Start | See below |

An input datagram can carry the checksums of the sender's newest confirmed step. A step is compared when such a report names it. It is missing
when a later step was compared, or the scene ended, without one. Lost datagrams and steps confirmed several at a time leave missing steps,
so some are normal. A fight with no compared step shows that the two games were never checked against each other. Menu steps count as
neither, because their checksums differ between two installs.

| Field of `start_skip` | Meaning |
| --- | --- |
| `boundary`, `port` | Step and player |
| `masked` | Whether the button was hidden from the game |
| `phase`, `phase_read`, `scene` | What the filter decided from |
| `counter`, `counter_after` | The game's input counter at the start of the step and after it |
| `counter_restart` | The game set the counter back during this step |

Compare the rows of both computers for one step. They show whether the two filters decided differently and whether the counter was set back in
different steps.

## Corrections

`tick-correction.jsonl` has a queue of 1 MiB and its own writer. A row that does not fit is dropped whole. Every correction writes a
`correction` row at its restore and a `correction_end` row at the first boundary after it. The last row is `correction_journal_end`:

| Field | Meaning |
| --- | --- |
| `rows_written`, `bytes_written` | What reached the file |
| `rows_dropped`, `bytes_dropped`, `dropped_<kind>` | What did not fit into the queue, in all and by kind |
| `rows_unwritten`, `write_failed` | What was lost when writing failed |
| `queue_capacity_bytes`, `queue_high_water_bytes` | Size of the queue and the most that was ever in it |
| `owner_enqueue_max_ns`, `worker_write_max_ns` | Longest time to queue a row and to write one |
| `worker_writes_over_ms` | Writes that took longer than 1, 5, 16.7, 50 and 100 ms |

The end of the session waits up to 100 ms for this row. It can be missing, and the last line of the file can be cut off: a line without a line
break at its end is not complete.

`locks_busy` in a `correction` row lists the locks of the game that were still taken when the wait for them ran out: address or id, owner and
whether a thread waits for it. A lock with neither owner nor waiter could not be read.

`fault_remaps` in a `correction` row counts the changes of the memory map since the start. `remapped_in_window` says whether one of them fell into
the steps that this correction takes back; [rollback-memory.md](design/rollback-memory.md#memory-map-changes) says what that means.

### Pages with two writers

A rewind gives a page back whole. The row `correction` shows the pages that the game's main thread and another thread both write.
[rollback-memory.md](design/rollback-memory.md#catching-the-other-writes) says what each order means.

| Field | Meaning |
| --- | --- |
| `undo_pages` | Pages this rewind put back: address, program counter and link register of the main thread's write, step |
| `undo_foreign_pages` | Pages another thread wrote first, so that step's writes to them stay: address, step |
| `fault_foreign`, `fault_foreign_pages` | How often another thread wrote a page first since the start, and how many pages |
| `fault_shared` | How often the main thread wrote a page first that another thread wrote first in an earlier step |

A page that is in both lists has two writers. A page that another thread only ever writes second is in neither count.

To see those writes, take the pages of `undo_pages` into a page list (`DRTWS001` in
[compatibility-identifiers.md](compatibility-identifiers.md#memory-and-mismatch-files)) and run a fight without an opponent in a diagnostic
build. `PBD_TICK_PROBE_PAGES` names the list, `PBD_TICK_PROBE_OUTPUT` a folder, `PBD_TICK_TRACE` a new file and `PBD_TICK_HOLD_INDEX` a step of the
fight. The main thread stands still there for `PBD_TICK_HOLD_MS`. The pages are written to `tick-probe-<step>-before.bin` and
`tick-probe-<step>-after.bin` around it, so another thread wrote every byte that differs.

### Under Wine

Times are counted there, not measured, because reading the clock costs too much. Instead a `host_timing` row follows every 600 live steps and the
end of the session. It holds the steps and the time of that stretch, the speed, the median and the 95th percentile of a step (in halves of a
millisecond), and how much the counters of corrections, write faults and page protection grew. The last bin reports 100 ms and also
includes every longer step.

## One row for every game

When a fight between two computers ends, the game queues a row for `match-summaries.jsonl`. An unfinished game
has `completed` false. The file grows with every session that uses the folder. A full queue or a write failure can leave a gap.
The writer makes up to three attempts if no bytes were written. After a complete write it retries only the flush.
A short write can leave a partial line. The next row starts on a new line.

| Field | Meaning |
| --- | --- |
| `schema` | 2 |
| `game`, `completed`, `build` | Number in the session, whether it was played to its end, version of the emulator |
| `stage`, `fighter_rows` | Stage and the two character rows. Null when they could not be read. |
| `fight_ticks`, `fight_wall_ns` | Fight steps, and the time from the first to the last with the breaks between rounds |
| `fight_intervals`, `fight_active_ns` | Pairs of fight steps that follow each other, and their time |
| `fight_speed_percent` | Speed from these two. 100 is 60 steps a second. |
| `frames_over_20_25_33_ms` | Pairs that took longer than 20, 25 and 33 ms |
| `corrections_depth_1_to_8_plus` | Corrections by the number of repeated steps |
| `longest_corrected_frame_ns` | Longest time between two steps with a correction in between |
| `longest_correction_ns` | Longest correction alone |
| `prediction_holds` | Waits for the other player's input: `count`, `total_ns`, `longest_ns` |
| `input_delay`, `opponent_input_delay` | Delay of this player and, when each has an own one, of the other |
| `delay_steps`, `delay_min`, `delay_max` | Changes of this player's delay during the game, and the lowest and highest value |
| `peer_delay_mismatch`, `peer_lead_short` | Reports of another delay than agreed, and inputs with less lead than agreed. Of the session so far. |
| `phase_delay_forced`, `phase_delay_predrops` | Left out to [end a longer delay](design/netcode-phase-delay.md) and before a predicted fight. As above. |
| `automatic_zero` | `not_requested`, `refused`, `granted` or `not_selected`: automatic delay of zero steps |
| `rtt_samples`, `rtt_median_us`, `rtt_p95_us` | Round trips, from the last 128 of the session |
| `lead_samples`, `mean_lead_milliticks` | How far this game ran ahead of the other, in thousandths of a step |
| `foreign_first_writes` | Writes by other threads that hit a protected page for the first time in a step |
| `foreign_first_writers` | Up to four of these threads: `thread_id`, `page`, `guest_thread` |

The times are taken when a step begins. They say nothing about when a picture reached the screen. The writes of other threads are only seen on
pages that are protected; pages of the [saved list](design/rollback-memory.md) and later writes to the same page are not counted.

## Rejected sound packets

`atrac-failure.jsonl` normally records the error, lengths and decoder context (schema 3). The log gives the error and length.
Only a diagnostic build with `PBD_SESSION_DUMP_MATCH=1` can also keep a rejected packet in the file (schema 2).
Keep these diagnostic files local. For a row containing a complete packet, the offline check works as follows.
`tools/atrac_failure_packet.py` writes the packet to a file, and `tools/atrac_au_replay.cpp`, compiled as its first lines say, decodes it
with FFmpeg alone. Compare the result with the failure in the running decoder.

## Health

`session-health.snapshot` is one page of 4,096 bytes that is written again and again in the same place. It starts with `PBD-HEALTH-1` and has a
checksum, so a reader can tell a half-written page. `session-health.jsonl` has the same rows one after another.

| State | Meaning |
| --- | --- |
| `running` | In a fight, and the last step was less than a second ago |
| `waiting` | In a fight without a new step for a second, or the connection is being repaired |
| `loading` | Not in a fight |
| `paused` | Paused |

## Freeze reports

`freeze-probe.txt` gets a report when no step has begun for more than four seconds. Pauses, a held game and an open menu do not count. The report
has the last step, the state of the renderer, of every PPU thread and of the game's geometry and draw queues. The PPU threads and the renderer are asked and
get 10 ms to answer. The rest is read from outside, without waiting for a lock. So a value may be old, may not match the next one, or may be
marked as unavailable.

The report ends nothing. Another rule does: a game that stands still for 60 seconds in a fight while packets of the other player still arrive
ends the session with `game_stall_timeout`. The other player can leave after ten.

## Times of long operations

`stall-metrics.csv` has one row for every measured operation. The queue holds 65,536 rows; when it is full, rows are dropped and the last row
says how many.

| Column | Meaning |
| --- | --- |
| `begin_ns`, `end_ns` | Steady clock |
| `thread`, `boundary` | Thread of the host, and the step |
| `site` | What was measured |
| `bytes`, `detail` | Depends on `site` |
| `kernel_*`, `user_*`, `cycles_*` | Processor time of the thread at the start and the end |
| `cpu_valid` | 0 when these were not taken |

- Copying single pages and waiting for a lock are recorded from one millisecond, without processor time.
- `clock_anchor`, every five seconds on Windows, ties the steady clock to the time of day: `bytes` is the time of day in nanoseconds, read between
  `begin_ns` and `end_ns`.
- `image_present_accepted` marks a new picture handed to the display: `bytes` is the session's number and `detail` the segment. The time at which
  the monitor shows it is not known.
- `image_present_unavailable` is a picture that could not be matched to a step. It does not count as a new one. `bytes` is the thread, `detail`
  holds the reasons as bits: 0 window shown, 1 live, 2 matched, 8 to 15 command, 16 accepted, 17 flip checked.

## Switches

| Switch | Effect |
| --- | --- |
| `PBD_MEASUREMENT=0` | See [Files](#files) |
| `PBD_FN_MAX_EVENTS` | How many events the function probes may record. Without it, none. |

A diagnostic build is made with `-DPBD_DIAGNOSTIC_BUILD=ON` (CMake) or `/p:PbdDiagnosticBuild=true` (MSBuild). Only such a build contains the code
that causes faults on purpose. Some test switches also work in an ordinary build; [environment-controls.md](environment-controls.md) names every
switch.
