# Environment controls

The emulator's switches are environment variables named `PBD_*`. It reads them from one snapshot
(`rpcs3/Emu/PBD/core/session/pbd_environment_snapshot.h`), taken at process start, at every boot and after each change
the process makes to its own environment. The catalogue (`core/session/pbd_environment_names.h`) lists every name the
snapshot holds: the player switches below, then the diagnostic names.

## Player switches

The route is where the launcher, Setup or a replay tool sets the switch. "Every game" means the shared launch settings.

| Name | Route | Meaning |
|---|---|---|
| `PBD_AUDIO_ICON_PATH` | Every game | Icon for the Windows audio session. |
| `PBD_BATTLE_CLOCK` | Online, Practice, Spectate, Replay | Game-clock policy; 2 is the battle clock. |
| `PBD_BLACK_PROBE` | Online | Black-frame record path. |
| `PBD_BOOT_MEDIA_RETIRE` | Setup, Replay | 1 skips the title movie at a fresh boot. |
| `PBD_BOOT_TARGET` | Setup, Replay | Screen a direct boot navigates to. |
| `PBD_BOOT_WITNESS`, `PBD_BOOT_WITNESS_DRAWS` | Setup, Replay | Boot record path; its draw observations (default on). |
| `PBD_CHECKPOINT_COMPATIBILITY_KEY` | Online, Practice | Compatibility key the loaded checkpoint must carry. |
| `PBD_CHECKPOINT_COMPAT_V1_0000000000000000000000000000000000000000000000000000000000000003` | Setup | Marker in the binary that Setup and the launcher read; never set. |
| `PBD_CLIPS_CONFIG_FILE`, `PBD_CLIPS_STATUS_FILE` | Every game | Clip settings and status files. |
| `PBD_CONTROLLER_CONFIG`, `PBD_CONTROLLER_INITIAL` | Every game | Controller settings file; the controller selected at start. |
| `PBD_CUSTOM_CATALOGUE` | Practice, Customize | Verified costume catalogue file. |
| `PBD_CUSTOM_LOOKS` | Practice, Customize, Offline | 1 turns on local custom looks. |
| `PBD_CUSTOM_PICTURES` | Every game | Index of local costume pictures. |
| `PBD_CUSTOMIZE_REQUEST` | Customize | Customize request file. |
| `PBD_DIAGNOSTIC_BUILD` | none | Name of the build flag; no route sets it. |
| `PBD_DISPLAY_SHAPE` | Every game; Setup for a 4:3 player's own checkpoints | `4:3` shows the game in a 4:3 picture with the same game logic as 16:9; unset or `16:9` is the game's own picture. |
| `PBD_FIRST_RUN_CHECKPOINT_KIND`, `PBD_FIRST_RUN_EXE_SHA256` | Setup, Replay | Checkpoint kind and emulator identity a first run verifies. |
| `PBD_FIRST_RUN_RUN_ID`, `PBD_FIRST_RUN_VERIFY_PATH` | Setup | First-run identity and verification file. |
| `PBD_FIXTURE_BATTLE_COUNTER`, `PBD_FIXTURE_INPUT_COUNTER`, `PBD_FIXTURE_PLAYER_SHA256`, `PBD_FIXTURE_SCENES` | Online, Spectate, Replay | Checkpoint state a start verifies. |
| `PBD_FN_MAX_EVENTS` | Replay | Probe rows kept; 0 keeps none. |
| `PBD_FN_PROBES`, `PBD_FN_SKIPPABLE` | Spectate, Replay, Setup | Probe sites, and entries compiled with a skip test. |
| `PBD_GAME_HOST` | Every game | Window-hosting contract with the launcher. |
| `PBD_GAME_SETTINGS_JSON`, `PBD_GAME_SETTINGS_CHANGES` | Every game | Saved game settings; where in-game changes go. |
| `PBD_HLE_ORDER_EXPECT` | Online | Expected firmware slot digest; a mismatch refuses the checkpoint. |
| `PBD_INPUT_LIVE_DIR`, `PBD_INPUT_LIVE_RUN_ID`, `PBD_INPUT_LIVE_DEADMAN_POLLS` | Setup, Replay | Live menu commands: folder, run identity, poll limit. |
| `PBD_INPUT_TAPE`, `PBD_INPUT_TAPE_SAVESTATE` | Online, Practice, Setup | Recorded menu input, and the savestate it ends in. |
| `PBD_JIT_COPY16` | Online | 1 compiles 16-byte copy loops to one copy. |
| `PBD_LAUNCHER_PID` | Setup | Launcher process, for focus and navigation. |
| `PBD_LDD_PADS` | Online, Spectate, Replay, Setup | Virtual pad ports the session owns. |
| `PBD_LOBBY_PRESELECT` | Online | Fixed picks for a lobby start. |
| `PBD_LOCAL_STANDBY_CHANNEL`, `PBD_LOCAL_STANDBY_TOKEN` | Online, Replay | Ready-game folder and the token that binds it. |
| `PBD_MATCH_REPLAY_RECORD`, `PBD_MATCH_REPLAY_CLEAN_STATE`, `PBD_MATCH_REPLAY_RECIPE_SHA256`, `PBD_MATCH_REPLAY_STATE_SHA256` | Online, Spectate, Replay | Match recording, and the clean start it is bound to. |
| `PBD_MATCH_SEED` | Online, Spectate, Replay | Match reseed base; both players use the same. |
| `PBD_MATCH_STANDBY_CHANNEL` | Online | Folder of an online game held before binding. |
| `PBD_MEASUREMENT` | Every game | 0 turns off measurements only test runs read. |
| `PBD_MENU_CHANNEL` | Online, Practice, Customize, Offline | Overlay menu folder. |
| `PBD_NAVIGATE_REQUEST` | Setup | Return and exit request file. |
| `PBD_NET_OVERLAY` | Every game | 1 shows the connection line. |
| `PBD_NOTICE_ART` | Replay | Notice art folder. |
| `PBD_OFFLINE_PLAY` | Offline | 1 starts offline Versus without a session. |
| `PBD_ORDINARY_OUTPUT`, `PBD_ORDINARY_PRODUCERS`, `PBD_ORDINARY_SCOPES` | Online, Setup | Ordinary measurement folder, producer counters, timing scopes. |
| `PBD_PAD_CANONICAL` | Online, Practice, Spectate, Replay | Canonical pad words for session input. |
| `PBD_PEER_ADDRESS`, `PBD_PEER_LOCAL_PORT`, `PBD_PEER_REMOTE_PORT` | Online | Peer address and ports. |
| `PBD_PEER_AUTH_REQUIRED`, `PBD_PEER_AUTH_PIPE`, `PBD_PEER_AUTH_NONCE`, `PBD_PEER_AUTH_SET_ID` | Online | Authenticated key delivery; no key bytes pass through the environment. |
| `PBD_PEER_ALLOW_AUTO_ZERO` | Online | 1 lets automatic delay choose 0. |
| `PBD_PEER_BALANCE`, `PBD_PEER_USE_ARRIVED`, `PBD_PEER_LEARN_ENDPOINT` | Online | Lead balancing, early use of arrived input, endpoint learning; set to 1. |
| `PBD_PEER_DELAY` | Online | Minimum correction delay. |
| `PBD_PEER_DELAY_FLOOR` | Online | Lowest delay this seat may change to (0-5); with `PBD_PEER_OPPONENT_DELAY`. |
| `PBD_PEER_DELAY_LOCKED` | Online | 1 keeps the delay for the whole set (Ranked). |
| `PBD_PEER_FIGHT_START` | Online | First fight tick for the phase-delay policy. |
| `PBD_PEER_INPUT_DELAY` | Online | Input delay 0-6, or automatic. |
| `PBD_PEER_LIVE` | Online | 1 takes live controller input. |
| `PBD_PEER_MAX_PREDICTION` | Online | Most unconfirmed frames predicted. |
| `PBD_PEER_NAME` | Online | Name on the peer-wait screen. |
| `PBD_PEER_OPPONENT_DELAY` | Online | The other seat's opening delay (0-5); each seat then runs its own delay. |
| `PBD_PEER_ROLE` | Online | Peer side; selects peer mode. |
| `PBD_PEER_ROUTE` | Online | `relay` shows the Relay tag. |
| `PBD_PEER_SESSION` | Online | Transport session tag. |
| `PBD_PEER_WAIT_MS` | Online | Early-input wait in milliseconds. |
| `PBD_PLAYER_PLATES` | Online | Display profiles for a direct match without a set. |
| `PBD_PRACTICE_BUTTON_MAP`, `PBD_PRACTICE_GLYPHS` | Practice, Replay | Practice button map and prompt glyphs. |
| `PBD_PRACTICE_DUMMY`, `PBD_PRACTICE_RESET`, `PBD_PRACTICE_REWIND`, `PBD_PRACTICE_ROLLING` | Practice | Dummy, reset, rewind and rolling-correction controls. |
| `PBD_PRACTICE_HINT` | Practice | 1 shows the opening hint. |
| `PBD_PRACTICE_LESSON_CHANNEL`, `PBD_PRACTICE_STORE` | Practice | Lesson folder; saved recordings and settings. |
| `PBD_PRACTICE_REWIND_QUIET` | Practice | 1 runs rewind without an update trace. |
| `PBD_PREPARE_FOR` | Online, Spectate | `lobby` or `watch`: a hidden start compiles that mode's code. |
| `PBD_PRESENT_OUTPUT`, `PBD_PRESENT_IDENTITY_FLIP`, `PBD_PRESENT_IDENTITY_QUEUE_TAG` | Online, Practice | Frame capture, its flip selection and queue tags. |
| `PBD_PRESENT_TAG_TRACE`, `PBD_PRESENT_WAIT_TRACE` | Online, Practice | Frame-tag and present-wait records. |
| `PBD_QUIET_WINDOW` | Every game | 1 hosts the window and first sound quietly. |
| `PBD_RANK_BADGES`, `PBD_RANK_NAMES` | Online, Practice, Replay | Rank badge folder; rank names. |
| `PBD_RANK_SCREENS` | Online | 1 drives the stock Ranked screens. |
| `PBD_RENDER_RESOLUTION` | Every game | Render size or scale. |
| `PBD_REPLAY_CONTROLS`, `PBD_REPLAY_VIEWER` | Replay | Replay controls and viewer. |
| `PBD_REPLAY_DEFAULT_SIDE`, `PBD_REPLAY_LEFT_CHARACTER`, `PBD_REPLAY_RIGHT_CHARACTER` | Replay | Take Control side and menu labels. |
| `PBD_REPLAY_SET` | Replay | The set score going into the replay's game, for its score strip: `{"schema":"pbd-replay-set-1","firstTo":n,"left":n,"right":n}`. |
| `PBD_REPLAY_STANDBY`, `PBD_REPLAY_STANDBY_SHARED` | Replay | A replay game held before its file is bound. |
| `PBD_REPLAY_TAKEOVER`, `PBD_REPLAY_TAKEOVER_FAST`, `PBD_REPLAY_TAKE_SECONDS` | Replay | Take Control, its fast route and timed length. |
| `PBD_REPLAY_V2_GAME` | Replay | Replay file to play. |
| `PBD_REPLAY_V2_RECORD` | Online | 1 records each game. |
| `PBD_REPLAY_V2_REQUEST` | none | Replay request file. |
| `PBD_REPLAY_WITHHOLD_AT_RISK` | Online | 1 withholds a frame finished while a restore is pending. |
| `PBD_RESTORE_READBACK` | Online | Restore check: `off` or `first4`. |
| `PBD_RESTORE_RENDER_WAIT_MS` | Online | Renderer wait at a restore; 0. |
| `PBD_ROUND_LIFECYCLE` | Practice, Spectate, Replay | 1 keeps one network identity across phases. |
| `PBD_SESSION` | Online, Practice, Customize, Spectate, Replay | 1 runs a session. |
| `PBD_SESSION_POLICY` | Online | `direct-v1` selects the direct policy. |
| `PBD_SESSION_BLOCKING_LOADS`, `PBD_SESSION_KEYED_DRAWS` | Online, Spectate, Replay | Blocking loads and keyed draws; set to 0. |
| `PBD_SESSION_EXIT_GATE`, `PBD_SESSION_STAGE_SYNC` | Online, Spectate, Replay | Loading gate and stage reseed. |
| `PBD_SESSION_FAILSTOP`, `PBD_SESSION_MASK_START`, `PBD_SESSION_START_SKIP` | Online, Spectate, Replay | Fail-stop, masked and skipped start. |
| `PBD_SESSION_MENU_HASH` | Online, Spectate, Replay | Menu-state hash mask. |
| `PBD_SET_CHANNEL`, `PBD_SET_BUILD`, `PBD_SET_COMPAT`, `PBD_SET_EMULATOR_SHA256` | Online | Lobby set folder and the identities it admits. |
| `PBD_SETUP_CATALOGUE_OUTPUT` | Setup | Where Setup writes the costume catalogue. |
| `PBD_SOUND_OPTIONS` | Every game | The player's sound options. |
| `PBD_SPECTATOR_CHANNEL`, `PBD_SPECTATOR_STANDBY`, `PBD_SPECTATOR_FROM_START` | Spectate | Watcher folder, held watcher, start from the clean start. |
| `PBD_SPECTATOR_NATIVE_2`, `PBD_SPECTATOR_NATIVE_3` | Spectate | Start from a game-start capsule; paired with the players' start. |
| `PBD_STOP_FILE` | Online, Practice, Spectate | STOP file the session polls. |
| `PBD_THROW_BREAK` | Online | Throw break rule for a start without a bind. |
| `PBD_TICK_CAPTURE_THREADS` | Online | Checkpoint copy helpers, at most three. |
| `PBD_TICK_EFFECT_HASH` | Practice, Spectate, Replay | Effect-state hashing in tick rows. |
| `PBD_TICK_HOLD_INDEX`, `PBD_TICK_HOLD_MS` | Practice, Spectate, Replay | First held boundary and hold length. |
| `PBD_TICK_PROBE_PAGES`, `PBD_TICK_PROBE_OUTPUT`, `PBD_TICK_EXCLUSIONS`, `PBD_TICK_UNDO_DENY`, `PBD_TICK_UNDO_ADMIT_IO_SPANS` | Practice | Practice rewind capture: pages, output, excluded and denied ranges, I/O spans. |
| `PBD_TICK_UNDO_CAPTURE` | Practice | `fault` capture. |
| `PBD_TICK_TRACE` | Online, Replay | Tick record path. |
| `PBD_TOUCHPAD_CLICK` | Every game | Touchpad click mapping. |
| `PBD_UPDATE_TAPE`, `PBD_UPDATE_TRACE` | Online, Practice, Spectate, Replay | Session input sequence and record; either asks for the rollback session. |
| `PBD_VOICE_CLAIM_LOCK` | Online, Practice, Spectate, Replay | 1 serializes voice claims. |
| `PBD_VOICE_TRACE` | Online | Voice record path. |

## Diagnostic build only

| Name | Meaning |
|---|---|
| `PBD_ANCHOR_DUMP` | Guest-memory snapshots at game and round anchors. |
| `PBD_BOOT_SCREENSHOTS` | 1 captures boot screenshots. |
| `PBD_CHECKPOINT_HOLD_TRIAL` | 1 selects the checkpoint hold timing trial. |
| `PBD_CONTROLLER_TAKEOVER` | 0 turns off controller takeover. |
| `PBD_CUSTOMIZE_TRIAL_ROW`, `PBD_CUSTOMIZE_TRIAL_OUTPUT`, `PBD_CUSTOMIZE_TRIAL_PAD` | Scripted Customize trial. |
| `PBD_EARLY_FLUSH_LIVE` | 0 hands each frame to the renderer after the game's vblank wait, not at its flip tail. |
| `PBD_DIAGNOSTIC_TEST_MODE`, `PBD_DIAGNOSTIC_TEST_SCALE`, `PBD_DIAGNOSTIC_TEST_FAIL_FILE`, `PBD_DIAGNOSTIC_TEST_FAIL_AFTER_BYTES` | Diagnostic file capacity scaling and forced write faults. |
| `PBD_FN_DISPATCH`, `PBD_FN_DISPATCH_SLOTS`, `PBD_FN_TASK_DISPATCH`, `PBD_FN_SKIP_TASKS` | Task dispatch probes and task skips. |
| `PBD_FN_SKIP`, `PBD_FN_SKIP_GATE`, `PBD_FN_SKIP_UNLESS` | Runtime skips and their gates. |
| `PBD_FN_REGS` | Registers recorded with probe rows. |
| `PBD_FN_RNG_AUDIT`, `PBD_FN_RNG_FENCE`, `PBD_FN_RNG_FENCE_EXIT`, `PBD_FN_RNG_REPAIR`, `PBD_FN_RNG_EXIT`, `PBD_FN_RNG_OFFSET` | Random generator audit, fences and repair. |
| `PBD_HLE_ORDER_DUMP`, `PBD_PPU_JIT_MAP` | Firmware slot table; compiled PPU address map. |
| `PBD_HOST_FORCE` | `wine` forces the Wine host policy. |
| `PBD_INPUT_TRACE`, `PBD_INPUT_TRACE_MAX_EVENTS` | Pad read trace. |
| `PBD_NATIVE_CHECKPOINT_OUTPUT`, `PBD_NATIVE_PROBE_OUTPUT`, `PBD_NATIVE_PROBE_EVIDENCE` | Inspection checkpoint and its evidence. |
| `PBD_NATIVE_CAPTURE_PLAYER_SHA256`, `PBD_NATIVE_ROLLBACK_STATE` | Native capture admission and an explicit rollback state. |
| `PBD_ORDINARY_CPU_SCOPES`, `PBD_ORDINARY_FIRST_COUNTER` | CPU scopes; metrics of a loaded generation. |
| `PBD_OWNER_TIMELINE`, `PBD_PEER_TRACE_INPUTS` | Owner-thread timeline; per-tick peer input. |
| `PBD_PAD_SYNTH`, `PBD_PAD_SYNTH_MENU_SAFE`, `PBD_PAD_SYNTH_MENU_WANDER`, `PBD_TEST_PADS` | Synthetic pad input. |
| `PBD_PICK_TRANSITION` | Writes a selection-transition word. |
| `PBD_PRACTICE_DUMMY_TEST`, `PBD_PRACTICE_REWIND_TEST` | Scripted Practice dummy and rewind. |
| `PBD_PRESENT_IDENTITY_ANYTIME`, `PBD_PRESENT_IDENTITY_COUNTER`, `PBD_PRESENT_IDENTITY_SEGMENT`, `PBD_PRESENT_TARGET_OFFSETS`, `PBD_PRESENT_TARGET_SEGMENT` | Selected frame identity captures. |
| `PBD_REPLAY_CONTROL_TEST`, `PBD_REPLAY_VIEWER_EVENTS`, `PBD_REPLAY_ROUNDS` | Scripted replay actions, viewer events and round list. |
| `PBD_REPLAY_END_INDEX`, `PBD_REPLAY_FAST_TO`, `PBD_REPLAY_FAST_UNTIL_MATCH`, `PBD_REPLAY_FAST_RATE` | Replay end and fast-forward. |
| `PBD_REPLAY_EXACT` | 1 holds every frame to all of the recording's hashes. |
| `PBD_REPLAY_REWIND`, `PBD_REPLAY_REWIND_MIB` | 0 turns off replay rewind; its memory budget. |
| `PBD_REPLAY_SKIP_DRAWS`, `PBD_REPLAY_VBLANK`, `PBD_REPLAY_WITHHOLD_EXACT`, `PBD_RESTORE_SUSPEND` | Correction draw skips, vblank credits, exact withholding, suspended restores. |
| `PBD_REPLAY_SYSCALL_TIMING` | Syscall times in correction rows. |
| `PBD_REPLAY_TAKE_AT`, `PBD_REPLAY_TAKE_RESUME_MS`, `PBD_TAKEOVER_AUDIT` | Scripted Take Control and its audit. |
| `PBD_ROUND_TRANSITIONS` | 1 relaxes single-round boundary checks. |
| `PBD_RSX_WAIT_DIAGNOSTICS` | 0 silences the RSX wait report. |
| `PBD_SAVED_FIGHTER_PROBE_INDEX` | Saved-fighter inspection at an input index. |
| `PBD_SESSION_DRAW_CENSUS`, `PBD_SESSION_DUMP_MATCH`, `PBD_SESSION_MATCH_SNAPSHOT` | Draw counts and match memory snapshots. |
| `PBD_SESSION_EXIT_GATE_LAG`, `PBD_SESSION_OPTIONS`, `PBD_SESSION_SETTLE_MS`, `PBD_SESSION_SETTLE_SCENE` | Gate lag, option sync and loading settle. |
| `PBD_SESSION_REPLAY` | Legacy session input playback. |
| `PBD_SKIP_GUARD`, `PBD_SKIP_GUARD_RECORD`, `PBD_SKIP_GUARD_SUBSET`, `PBD_SKIP_GUARD_ENTRIES` | Skip guard. |
| `PBD_SPECTATOR_EXECUTED_TRACE`, `PBD_SPURS_LOAD_TRACE` | Executed watcher input; SPURS loads. |
| `PBD_SYNC_FRAME_COUNTER` | Initial frame counter for aligned starts. |
| `PBD_TEST_ANCHOR_PASTE` | Pastes a memory image at an anchor. |
| `PBD_TEST_EARLY_FLUSH`, `PBD_TEST_FLIP_RESET_DELAY_US` | Early flush of re-executed frames; a delayed flip reset. |
| `PBD_TEST_FREEZE_REMATCH` | One six-second Rematch stall. |
| `PBD_TEST_RANK_STAKE`, `PBD_TEST_RANK_PROMOTE` | Forced rank stakes and promotions in offline play. |
| `PBD_TEST_REPLAY_V2_DIRECT_GAME`, `PBD_TEST_REPLAY_V2_RECORD_SOURCE` | Replay input alias; injected recording source. |
| `PBD_TEST_SKIP_GUARD_TAINT`, `PBD_TEST_SKIP_GUARD_MISSING` | Forced skip guard faults. |
| `PBD_TEST_STAGE_CAMERA_FORCE`, `PBD_TEST_STEER_STAGE` | Runs every N-th re-executed camera draw; steers the stage select. |
| `PBD_TEST_VOICE_CLAIM_DELAY_US`, `PBD_TEST_VOICE_RENDEZVOUS_US`, `PBD_TEST_VOICE_RENDEZVOUS_TICK`, `PBD_TEST_VOICE_DROP_MAIN_STOP` | Voice claim delays, a held claimer and a dropped stop. |
| `PBD_THROW_BREAK_TECH_ROLLS` | Landing options count as escapes. |
| `PBD_TICK_ROUNDTRIP`, `PBD_TICK_BRANCH_RAW` | Capture and restore round trip. |
| `PBD_TICK_CORRECT_AT`, `PBD_TICK_CORRECT_DEPTH`, `PBD_TICK_PREDICT_RAW` | One forced correction. |
| `PBD_TICK_ROLL_BEGIN`, `PBD_TICK_ROLL_END`, `PBD_TICK_ROLL_DELAY` | Rolling correction window and the legacy peer profile. |
| `PBD_TICK_DUMP_INDEX`, `PBD_TICK_LATE_INDEX` | Memory snapshots and late state at chosen ticks. |
| `PBD_TICK_RING`, `PBD_TICK_UNDO_ADMIT` | Checkpoint ring size; admitted undo classes. |
| `PBD_UPDATE_START_INDEX` | First index of the input history. |
| `PBD_VOICE_CLAIM_TIMEOUT_US`, `PBD_VOICE_FATAL_TIMEOUT`, `PBD_VOICE_FATAL_DEADLINE_MS` | Voice claim timeout and fatal containment. |

## Build flag and replay refusal

`PBD_DIAGNOSTIC_BUILD` is a CMake option and the MSBuild property `PbdDiagnosticBuild`; both default off. A player
build compiles no reader of a diagnostic name, so each keeps its unset value there. The replay refusal list
(`core/replay/pbd_replay_switches.h`) is the same in both builds: a replay does not start while one of its names is set,
unless `PBD_TEST_REPLAY_DIAGNOSTICS=1`.
