# Direct session execution and status

`PBD_SESSION_POLICY=direct-v1` selects the native direct-peer execution policy. Its parsed description is immutable for
the session. Omit it for the explicit diagnostic route; an unknown value refuses setup. Run paths, peer identity,
prediction/input-delay settings, match seed and checkpoint provenance remain launch inputs.

The native policy owns the 616 restore pages, 35 capture-specific exclusions, undo-denied and I/O
allowed spans, write-fault capture, nine-entry ring, hold index 100, rolling start 110, clock version 2, round lifecycle,
replay vblank pacing, exact draw withholding, replay draw skips, reseed/stage probes and lobby loading-gate probes/lag 8.
The memory ranges are defined in `core/game/pbd_game_addresses.h`; the policy preserves their checkpoint compatibility. Replay capture
also applies the seven checkpoint writer exclusions from the same table. Raw memory overrides conflict with this named policy and are refused.
The shadow, stage model layer (only where the `stage_camera` gate allows it), player model (only where the
`player_draw` gate allows it) and skinning batch draws are not repeated on re-executed frames. The stage layer runs
when camera mode is 2 or unreadable, preserving cache writes the next live frame may read before drawing. It also runs
on stage 34 to retain the layer's fog updates, or when the stage is unreadable. Cold starts, held games and hidden
preparations compile the same draw tests, so they find the same compiled objects and both PCs run the same code.
Diagnostic ring-size, gate-lag and hold-time overrides are ignored in direct mode; input/prediction delay remains
a separate launch choice. Other numeric session fields consume the whole unsigned value: decimal digits, with
`0x` hex also accepted for seeds/counters and hexadecimal address ranges. Signs, whitespace, overflow and trailing
text are refused. Replay targets require exactly their documented colon-separated decimal fields.

Stage synchronization defaults on (`PBD_SESSION_STAGE_SYNC=0` disables it). A set channel, match standby channel, or
`PBD_PREPARE_FOR=lobby` enables the loading gate (`PBD_SESSION_EXIT_GATE=0` disables it). Native-owned probes follow
those choices; the launcher supplies no guest addresses. Extra diagnostic probes and other draw sets belong to
the diagnostic route.

Beside `update-inputs.jsonl`, native publishes these complete files through a temporary file and rename:

- `session-ready.json`: configuration, actual start-state checks and worker startup succeeded.
- `session-failed.json`: setup failed; its `reasonCode` is a stable native refusal code.
- `session-ended.json`: the owner/writer drained and the session ended; `reasonCode` is the final native end code.

Each has schema `pbd-session-status-1`, `state` (`ready`, `failed`, `ended`), `nativeGeneration`, `reasonCode` (null for
ready) and `checkpointUsable`. The latter is true after actual start-state validation, false when those checks fail,
and null when no checkpoint assessment was made. A timeout or unrelated configuration error alone does not mark a
checkpoint corrupt. Startup failure takes precedence over a ready file; an ended file records termination. These
files are additive host status, separate from checkpoint and replay encodings.
The writer publishes `ended` after final trace handling. In finite verification runs, a required row or final-write
failure changes its code to `output_failed`; continuous trace/Practice output is disposable.
Optional peer-input and health diagnostics can fail independently, without changing the session's result.

Lobby `PBD-MENU-1` snapshots carry `command=<positive command serial>` and kind `post_set`, `choice_rejected`, or
`set_ended`. Result/rejection snapshots are visible with `close=0`; end-set snapshots are hidden. Native acknowledges
only a matching serial/kind at a newer generation. Title and subtitle are presentation text. The one exception is an
`end_set` read while the game still waits at the session start for the other PC: nothing is drawn yet, so native
acknowledges it and ends as `lobby_set_ended` without waiting for its snapshot.

Ranked sets add three display-only inputs. The set command `rank_stakes` names what a set win and a set loss give each
player, `{"type":"rank_stakes","left":{"win","winRank","loss","lossRank"},"right":{...}}`, with the events `promote`,
`demote`, `place` or `none` and game rank indices 0-34; each replaces the last for the set its envelope names, and
`next_set` drops it. `next_set` may name each player's rank for the new set as `left.rank` and `right.rank` (0-36, null
or absent keeps the rank shown). The `PBD-MENU-1` key `rank=<up|down|attained>|<rank index>|<rating>|<change>` shows the
settled rank change on Set complete; `PBD_RANK_BADGES` names the folder of `rank_NN.png` badges the panel draws with it.
The launcher sets it to the absolute `<profile>/rank-badges` on every lobby launch; without it the panel names the rank
without a badge and the log says so once. A badge missing from the folder is looked for again, at most every 10 s,
when a later panel or a set's `vs_cards` arrives. A plate without its badge draws the rank's name from `PBD_RANK_NAMES`,
the launcher's names in index order joined with `|` (at most 37, each 1-24 printable ASCII bytes), which the launcher
passes with `PBD_RANK_BADGES`; when it is absent or malformed such a plate draws no words.

`PBD_RANK_SCREENS=1` turns on the stock Ranked screens (stake banner and life-bar marks, the rank-up screen at the
knockout that ends a set). Without it, these screens' callbacks and writes are absent unless offline rank-test
overrides enable them; preparation and play must agree on the resulting configuration.
A game's values are planned where its `continue_game` or `next_set` command is applied, before its `game_preparing` is
written, and kept until the next game's command. Its `game_preparing` and `game_started` both record them as
`start.rankScreens` `{"stakeLeft":0..2,"stakeRight":0..2,"promoteLeft":-1..34,"promoteRight":-1..34}` (only when one is
set, so the two starts stay equal apart from `nativeRound`), and the replay's game start as `capsule.rankScreens` with the
same four integer keys. A watcher's `begin_game` control carries them back as a root `rankScreens`, and a replay file as
`games[0].capsule.rankScreens`. The two PCs receive `rank_stakes` from their own launchers at different times, so each
announces its stakes with every scene barrier (`rank_stakes` and `prev_rank_stakes` in the version-12 input message); a
command plans from the stakes both PCs announced at the barrier before it, and from none while they differ, so both games and
all four records agree. A set's first game, and a game whose stakes reached one PC only after that barrier, has none. The
PLAYER DATA numbers under the life bars (a fighter's `record` in the manifest, `rank_stakes` or `next_set`, or an in-game
fighter's `records` table, plus the set's games) are announced the same way (`records` and `prev_records`, the last two
words): each scene barrier outside the stretch from the end of the VS screen to the end of the fight writes the numbers both
PCs announced, and zeros while they differ, so a record that reached only one PC shows on neither. The test switches `PBD_TEST_RANK_STAKE=left:<0..4>,right:<0..4>` and
`PBD_TEST_RANK_PROMOTE=left:<0..36>,right:<0..36>` force values into every VS game of offline play (`PBD_OFFLINE_PLAY=1`
without `PBD_SESSION=1`) and log the resulting words at both screens. A set, a watcher and the replay viewer ignore them,
and a replay refuses to start while either is set.

`rpcs3 --pbd-features` prints, without booting, `{"schema":"pbd-features-1","features":[...]}`. `rank-stakes-1` names
everything above: `rank_stakes`, the `next_set` ranks, `rank=`, `PBD_RANK_BADGES` and the `rankScreens` records. An older
emulator refuses each of these, so the launcher sends them only to an executable that contains the text `rank-stakes-1`.

`watch-fast-forward-1` names a watcher's catch-up drawn on screen at the live pace. An older emulator skips every draw of
a catch-up, so the launcher shows a fast-forward only on an executable that contains the text `watch-fast-forward-1` and
keeps the cover over the catch-up on any other.

`watch-turn-1` names the watcher's own turn in the lobby drawn over the game: `watch_ui`'s optional `turn` `{id, text}`,
drawn as YOUR TURN over the game and its cover while the watch is healthy, and the `turn` a watcher's pad event names
while it is drawn (`docs/design/spectator-wire.md`). An older emulator ignores the field, draws nothing and names no turn,
so the launcher sends `turn` only to an executable that contains the text `watch-turn-1` and says the turn some other way
on any other.

`ranked-notices-1` names the Ranked and Quick Match notices' inputs, all display only. `PBD-MENU-1` adds
`placing=<before>|<after>|<total>` (Set complete's placement count; `post_set` with `you=`; total 1-10, at most one set
between the two), `rival=<text>` (the other player's status; needs `you=` except on `challenger`), `link=<bars 0-4>|<words>`
(`post_set` only), `countdown_row=<row>` (needs `timer=`), and on `challenger` only `card=<caption>|<name>|<plate>` (a plate
is `r<0-34>`, `p<done>/<total>` or `-`), `ping=<bars 1-4>|<ms>` and `pill=placement`; `rank=` adds the kind `same`, and
`chosen=` may leave the other rows enabled. `PBD-SEARCH-1` adds `placing=<done>|<total>` to a running Ranked search.
`vs_cards` adds `mode` (`ranked` or `quick`) and each side's `character` (upper-case printable ASCII, 1-24 bytes), and each
side of `rank_stakes` may add `placement` `{"done","total"}` (total 1-10), which is not part of the stakes word the two PCs
compare; an invalid optional field reads as absent and is logged once. The notices draw the pictures in the folder
`PBD_NOTICE_ART` names, the absolute `<profile>/notice-art`; the folder is read only when its `version.txt` holds this
recipe's token, `pbd-notice-art-2`, and a picture missing when the game starts is looked for again like a badge. An
older emulator refuses the new menu and search keys, so the launcher sends every addition only to an executable that
contains the text `ranked-notices-1`.

`character-ranks-1` adds each manifest and `next_set` side's optional `ranks` table:
`[{"rows":[12,13],"rank":19}]`. Up to 64 groups cover rows 0-84 without duplicates; ranks are 0-36.
A table takes precedence over the scalar rank, resolves the actual selected row at shared scene boundaries,
and shows rank 0 for a character absent from the table. All costume rows of one character share its entry.
`next_set` replaces each supplied table, including an empty table; without a table the scalar behavior is unchanged.
Malformed tables resolve to empty tables, so a previous character's plate cannot leak into an unranked pick.

A manifest with `rankProfiles:true` publishes `start.rankProfiles` with absolute `left` and `right` sides,
each either `{"ranks":[...]}` or `{"rank":19}`. The service freezes and compares that display metadata
with the start, and a capable watcher's `begin_game` carries it verbatim. Selection streams resolve their
actual rows from this frozen table. Capsule watchers and saved replays use the ranks recorded with their players.
The launcher sends the manifest additions, next-set tables and watcher fields only when the executable
advertises `character-ranks-1`; an older launcher supplies none and retains its scalar behavior.
These fields never create stakes: Quick Match and lobby plates remain display-only.

`opponent-results-1` adds `PBD-MENU-1`'s `opponent=<plate>|<MMR or ->` for Set complete. It needs `post_set`, a score and
`you=`. A rank plate `r0`-`r34` requires MMR 0-99999; a placement plate `p<done>/<total>` requires `-` (total 1-10,
done at most total). The opposite side shows this settled standing at the result's large size instead of its small HUD
plate. The launcher omits the key unless the executable contains `opponent-results-1`.

`rpcs3 --pbd-host-info` prints, without booting, `{"schema":"pbd-host-info-1","host":"windows"|"wine"|"other","seen":...,
"wine","build","system","release","probe":{"thread_times_us","cycle_time","protect_us","write_fault_us","clock_ns"}}`: the
host and what one GetThreadTimes call, one VirtualProtect call, one write fault on a protected private page and one clock read
cost there. The launcher asks only under Wine, and only an executable that contains the text `--pbd-host-info`. The emulator
runs under Wine when ntdll exports `wine_get_version` (or, with that export hidden, when `HKCU\Software\Wine` and
`system32\winecfg.exe` both exist); `PBD_HOST_FORCE=wine` selects the same host policy on Windows. Native reads this
runtime override if present; [environment controls](environment-controls.md) describes route-specific inheritance. Under Wine only, timed scopes and points are counted without reading a clock (`stall-metrics.csv` keeps its
header, clock anchors and trace cost rows), the five-second process snapshot is skipped, RPCS3.log gets one `Host: Wine` line at
boot, and `tick-correction.jsonl` gets a `host_timing` row every 600 live ticks and at the session's end: the stretch's
`live_ticks`, `wall_ms`, `live_ticks_per_s`, `live_tick_ms_p50` and `live_tick_ms_p95` (0.5 ms bins), and the growth of
`replayed_ticks`, `corrections`, `hold_ms`, `faults`, `fault_handler_ns`, `arm_calls`, `arm_ns`, `ring_ns`, `scopes`,
`cpu_scopes` and `points`, with `wine`, `system`, `release` and `seen` repeated in every row.

`tick-correction.jsonl` has its own writer thread: the game thread formats each row into a reused buffer, copies it into
a 1 MiB queue without waiting for disk in the enqueue operation. A row that does not fit is dropped whole and counted.
Disk writes can still fail partway through a row. The writer attempts a `correction_journal_end` summary with: `rows_written`, `bytes_written`, `rows_dropped`,
`bytes_dropped`, the drops per kind as `dropped_predicted_update`, `dropped_corrected_update`, `dropped_correction`,
`dropped_correction_end`, `dropped_fault`, `dropped_host_timing` and `dropped_undo_policy` (flat keys, so no row type
name appears quoted in this row), `rows_unwritten` (queued rows lost to a failed write), `queue_capacity_bytes`,
`queue_high_water_bytes`, `owner_enqueue_max_ns`, `worker_write_max_ns`, `worker_writes_over_ms` (writes above 1, 5,
16.7, 50 and 100 ms) and `write_failed`. Rows count lines: a correction's `correction_clock` and `correction_end` rows
are two. The session's end waits up to 100 ms for the summary before it reports the end. A row that arrives after a
summary, such as a closing `host_timing` row when the end came between callbacks, causes another summary attempt; the parked game thread waits up to 100 ms for it, and a host that ends the process inside that wait leaves that row
last. A short write or teardown cancellation can leave a partial row, and a summary write can fail. The summary is
formatted without allocating, so only a failed write can leave it out; `write_failed` alone cannot prove that a
summary exists. Readers must validate each row and treat a last line without a newline as cut off.

Probe event recording defaults off; `PBD_FN_MAX_EVENTS` explicitly bounds it. `PBD_PEER_TRACE_INPUTS=1` enables the
bounded input trace queue, drained by the existing writer to `peer-inputs.jsonl` (recv/fill/assign rows and a final
dropped-record count). Sync checks and live counters remain active without these diagnostic traces.
`PBD_MEASUREMENT=0`, which the launcher sets for every game a player starts, turns off the measurement only test runs
read: the stall-metrics trace (`stall-metrics.csv`), the startup export `PBD_ORDINARY_OUTPUT` asks for outside a
session, and the owner's hold at the hold index and the boundary after it, with its `tick-probe-*` files. Any other
value, or none, keeps them; `PBD_TICK_ROUNDTRIP=1` is refused without them.
Freeze reports are triggered once after an observed boundary and more than four seconds outside the callback
without another boundary, excluding pause, parked presentation and overlay holds. They combine the last complete
boundary-owner publication (atomic snapshot-slot transfer), the renderer's synchronized debug snapshot (try-lock),
and atomic liveness/pacing facts with best-effort outside reads. Under registry lifetime protection, the writer
copies saved PPU PC/LR, r3-r6, function names and saved syscall arguments; a moving owner can yield stale or mixed
values. It also reads saved RSX FIFO, DMA-control and semaphore fields, which do not identify a live host PC or
driver call. Triggered scene/subscene and geometry manager/list/draw images use `vm::try_read_nonblocking`;
registry/object try-lock failures are marked unavailable. No guest thread is asked to run or suspended, and the
reads are not one coherent snapshot. Session and peer liveness policy decides termination. See
[ARCHITECTURE.md](../ARCHITECTURE.md#threads).

The guest fault branches listed here are compiled only with CMake `-DPBD_DIAGNOSTIC_BUILD=ON` or MSBuild `/p:PbdDiagnosticBuild=true`.
Builds without that flag omit the voice delay/rendezvous/drop-stop, flip-reset delay, anchor paste, forced camera/skip failures,
early flush, stage steering and synthetic pad branches. Product scripted input and replay controls remain available. This flag does not exclude every diagnostic
execution control: sink failures, rematch freezes, rank forcing and scripted correction routes still have runtime
gates. [Environment controls](environment-controls.md) classifies every PBD switch, its reader and launcher assignment.

## Per-game netcode summary

Live peer games accumulate one native summary from battle entry until battle-scene exit. `finish_match_summary()`
formats it and, for a session with a status directory, appends one newline-terminated row to `match-summaries.jsonl`.
An active interrupted game is finalized at orderly teardown with `completed:false`. The append handle uses
`write_checked` and `sync_checked`; failure is logged without changing the game's result. A reused folder retains
earlier appended sessions. This writer neither limits the file to 64 rows nor emits `match_summaries_dropped`.
`session-input-policy.json` is a separate end record of input-filter totals, not a summary container.
A crash can interrupt an append, so readers must validate complete rows. These are boundary timings, not proof
that an image reached the display.

The boundary owner keeps fixed scalar counters and eight correction-depth bins. It reuses the callback's health
stamp, ignores corrected re-executions and the second entry at the corrected boundary, and stores no per-tick summary
history. Formatting and file append occur at game end. `fight_ticks` counts first-pass fight observations. `fight_wall_ns` spans the first to last fight observation, including
round breaks; `fight_active_ns` and the strict 20/25/33 ms thresholds use adjacent fight observations only.
`fight_speed_percent` is `100 * fight_intervals / (60 * fight_active_ns / 1e9)`; no intervals means null.
`longest_corrected_frame_ns` is the boundary interval containing a correction (including its hold), whereas
`longest_correction_ns` is the restore/re-execution duration alone. `prediction_holds` counts non-lockstep peer-input
holds, including freshness and pacing waits, without resetting when that boundary corrects.

`stage` and `fighter_rows` are the game's stage id and selected character-table rows at battle entry (unreadable values
are null). `input_delay` is the applied session delay. `automatic_zero` is `not_requested` for fixed delay, `refused`
without both-PC capacity permission, `granted` when automatic zero was applied, or `not_selected` when permission
existed but negotiation selected another delay. RTT median (upper middle) and p95 (nearest rank) use the session's
existing last-128 round-trip sample ring at game end, not a new whole-game estimator; no samples means null.
`mean_lead_milliticks` averages the existing unsmoothed local-minus-remote lead estimates sampled at first-pass fight
boundaries; positive means this PC led. `build` is the verbose native version with revision and local-build marker.
The row is formatted after the game or at orderly teardown of an interrupted game. The native append file is
independent of the optional trace queues.

Summary schema 2 adds `foreign_first_writes` and `foreign_first_writers`. The count covers armed-page first writes by
foreign threads during this game, including repeated faults to the same page after a boundary re-arms it. It is not
a count of all foreign stores, unique pages, or proven writes concurrent with a restore. Up to four distinct writers
retain their first observed page; each sample has `thread_id`, `page` (a 4 KiB-aligned guest address) and
`guest_thread`. Guest CPU ids and native host thread ids have separate namespaces. The existing capture lock
serializes sampling and game start/end; an always-lock-free atomic total lets freeze schema 4 read the same current
game counter directly when triggered, even if the owner has stopped. Nothing is sampled per frame for this counter.
Static pages, excluded/unarmed pages and later stores into an already writable page remain outside this detector.
A foreign READ during a restore stays undetectable this way.

## Boundary contracts

`PBD_ROUND_TRANSITIONS=1` relaxes the one-round boundary checks when the battle counter resets: the consumer
expectation is re-anchored, and zero-tick boundaries and scene changes are recorded rather than rejected.
The rolling-correction and checkpoint-ring rules still apply.

With `PBD_ROUND_LIFECYCLE=1`, the dispatch index is the monotone network frame identity. The input-side game
counter may restart at a phase change, re-anchoring its expectation. Each boundary is a fight boundary with
one battle tick, or a non-fight boundary with the battle-side consumer frozen and pause clear. The battle-side
consumer equals its initial value plus the fight count. Scene pairs 17/44 and 16/44 are accepted; other
violations fail the session. The state is declared in `emulator/rollback/pbd_rollback_engine.h`.
