# Environment controls

The emulator's switches are environment variables named `PBD_*`. It copies them into a snapshot
(`rpcs3/Emu/PBD/core/session/pbd_environment_snapshot.h`) at process start, at every boot and after each change the
process makes to its own environment.

The catalogue (`core/session/pbd_environment_names.h`) lists the names of both tables. A search for a name in `rpcs3/`
finds the code that reads it.

## Player switches

The middle column gives examples of where a switch applies. Shared launch settings appear as “Every game”.
A mode can use native defaults or inherit settings from a ready game.

| Name | Use | Meaning |
|---|---|---|
| `PBD_AUDIO_ICON_PATH` | Every game | Icon for the Windows audio session. |
| `PBD_BATTLE_CLOCK` | Online, Practice, Spectate, Replay | Game-clock policy; 2 is the battle clock. |
| `PBD_BOOT_MEDIA_RETIRE` | Setup, Replay | 1 skips the title movie at a fresh boot. |
| `PBD_BOOT_TARGET` | Setup, Replay | Screen a direct boot navigates to. |
| `PBD_CHECKPOINT_COMPATIBILITY_KEY` | Online, Practice | Compatibility key the loaded checkpoint must carry. |
| `PBD_CLIPS_CONFIG_FILE`, `PBD_CLIPS_STATUS_FILE` | Every game | Clip settings and status files. Without a settings file named, the game records in the background; with one it cannot read, it does not. |
| `PBD_CONTROLLER_CONFIG`, `PBD_CONTROLLER_INITIAL` | Every game | Controller settings file; the controller selected at start. |
| `PBD_CUSTOM_CATALOGUE` | Every game | Costume catalogue file. |
| `PBD_CUSTOM_LOOKS` | Practice, Customize, Offline | 1 turns on local custom looks. |
| `PBD_CUSTOM_PICTURES` | Every game | Index of local costume pictures. |
| `PBD_CUSTOMIZE_REQUEST` | Customize | Customize request file. |
| `PBD_DISPLAY_SHAPE` | Every game, Setup | `4:3` shows a 4:3 picture with the same game logic. Unset or `16:9` is the game's own picture. |
| `PBD_DISPLAY_VIEW` | Every game | `arcade` selects the arcade zoom and HUD preset at 4:3. Unset is a PS3's 4:3 picture. Not read at 16:9. |
| `PBD_FIRST_RUN_CHECKPOINT_KIND`, `PBD_FIRST_RUN_EXE_SHA256` | Setup, Replay | Checkpoint kind and emulator identity a first run verifies. |
| `PBD_FIRST_RUN_RUN_ID`, `PBD_FIRST_RUN_VERIFY_PATH` | Setup | First-run identity and verification file. |
| `PBD_FIXTURE_BATTLE_COUNTER`, `PBD_FIXTURE_INPUT_COUNTER` | Online, Spectate, Replay | Counters that the loaded checkpoint must have. |
| `PBD_FIXTURE_PLAYER_SHA256`, `PBD_FIXTURE_SCENES` | Online, Spectate, Replay | Fighter records and scenes that it must have. |
| `PBD_FN_MAX_EVENTS` | Replay | Probe rows kept; 0 keeps none. |
| `PBD_FN_PROBES`, `PBD_FN_SKIPPABLE` | Spectate, Replay, Setup | Probe sites, and entries compiled with a skip test. |
| `PBD_GAME_HOST` | Every game | Window-hosting contract with the launcher. |
| `PBD_GAME_SETTINGS_JSON` | Every game | Saved game settings. |
| `PBD_GAME_SETTINGS_CHANGES` | Practice, Offline, Spectate, Replay | File for changes made in the game's settings menu. An online set names none and writes `game-settings-changes.json` beside its stop file. |
| `PBD_HLE_ORDER_EXPECT` | Online | Expected firmware slot digest; a mismatch refuses the checkpoint. |
| `PBD_INPUT_LIVE_DIR`, `PBD_INPUT_LIVE_RUN_ID`, `PBD_INPUT_LIVE_DEADMAN_POLLS` | Setup, Replay | Live menu command folder, run identity and replay poll limit. |
| `PBD_INPUT_TAPE`, `PBD_INPUT_TAPE_SAVESTATE` | Online, Practice, Setup | Recorded menu input and Setup's destination savestate. |
| `PBD_JIT_COPY16` | Online | 1 enables fusion of eligible 16-byte copy loops. |
| `PBD_LAUNCHER_PID` | Practice, Offline, Spectate, Replay | Launcher process, which may then come to the front. |
| `PBD_LDD_PADS` | Online, Spectate, Replay, Setup | Virtual pad ports the session owns. |
| `PBD_LOBBY_PRESELECT` | Online | Fixed picks for a lobby start. |
| `PBD_LOCAL_STANDBY_CHANNEL`, `PBD_LOCAL_STANDBY_TOKEN` | Ready local game | Ready-game folder and the token that binds it. |
| `PBD_MATCH_REPLAY_RECORD`, `PBD_MATCH_REPLAY_CLEAN_STATE` | Online | 1 records the match; the clean start it is bound to. |
| `PBD_MATCH_REPLAY_RECIPE_SHA256`, `PBD_MATCH_REPLAY_STATE_SHA256` | Online, Spectate, Replay | Digests of that start and of its recipe. |
| `PBD_MATCH_SEED` | Online, Spectate, Replay | Match reseed base; both players use the same. |
| `PBD_MATCH_STANDBY_CHANNEL` | Online | Folder of an online game held before binding. |
| `PBD_MEASUREMENT` | Every game | 0 turns off measurements only test runs read. |
| `PBD_MENU_CHANNEL` | Online, Practice, Customize, Offline | Overlay menu folder. |
| `PBD_MOVE_TRACE` | Online, replay reader | Folder for the tick rows: both fighters at every readable confirmed tick, one file a session. Unset records none. |
| `PBD_MOVE_TRACE_SESSION` | Replay reader | Name of the one saved game the replay reader records whole. |
| `PBD_NAVIGATE_REQUEST` | Practice, Offline, Spectate, Replay | File for Return to Launcher and Exit Game. |
| `PBD_NET_OVERLAY` | Every game | 1 shows the connection line, the leave prompt while Select is held and Practice's hold countdown. An online set without it still shows both input delays and the leave prompt. |
| `PBD_NOTICE_ART` | Online, Practice, Replay | Notice art folder. |
| `PBD_OFFLINE_PLAY` | Offline | 1 starts offline Versus without a session. |
| `PBD_ORDINARY_OUTPUT` | Online, Replay | Folder for the records kept of every run, such as the stall trace. |
| `PBD_PAD_CANONICAL` | Online, Practice, Spectate, Replay | 1 gives the game the same form of pad data whatever the device: sticks centred, no sensors or pressure. |
| `PBD_PEER_ADDRESS`, `PBD_PEER_LOCAL_PORT`, `PBD_PEER_REMOTE_PORT` | Online | Peer address and ports. |
| `PBD_PEER_AUTH_REQUIRED`, `PBD_PEER_AUTH_PIPE` | Online | 1 asks for a key; the pipe that delivers it. The key itself is never in a switch. No match against another PC starts without one: `peer_auth_key_missing`. |
| `PBD_PEER_AUTH_NONCE`, `PBD_PEER_AUTH_SET_ID` | Online | What the game shows on that pipe; the set of the first key. |
| `PBD_PEER_ALLOW_AUTO_ZERO` | Online | 1 lets automatic delay choose 0. |
| `PBD_PEER_AUTO_EXTRA`, `PBD_PEER_AUTO_BOTH`, `PBD_PEER_AUTO_DEPTH` | Online | A negotiated Auto opening of 1–3. Give the accepted steps (0–2), whether both depths were measured (0 or 1), and the other PC's depth (shared uses pair depth, 0–8, omitted if unknown). Omit all three for Custom. |
| `PBD_PEER_USE_ARRIVED` | Online | A scripted run may set 0 to defer received inputs. |
| `PBD_PEER_DELAY` | Online | Ticks before an arrived input is used with `PBD_PEER_USE_ARRIVED=0`; at least 1. |
| `PBD_PEER_DELAY_FLOOR` | Online | Lowest delay this seat may change to (0-5); with `PBD_PEER_OPPONENT_DELAY`. |
| `PBD_PEER_DELAY_LOCKED` | Online | 1 keeps the delay shared and disables manual changes (Ranked). |
| `PBD_PEER_FIGHT_START` | Online | First fight tick for the phase-delay policy. |
| `PBD_PEER_INPUT_DELAY` | Online | Native range 0–6 or automatic. The launcher offers 0–5 for manual delay. |
| `PBD_PEER_LIVE` | Online | 1 takes live controller input. |
| `PBD_PEER_MAX_PREDICTION` | Online | Most unconfirmed frames predicted. |
| `PBD_PEER_NAME` | Online | Name on the peer-wait screen. |
| `PBD_PEER_OPPONENT_DELAY` | Online | The other seat's opening delay (0-5); each seat then runs its own delay. |
| `PBD_PEER_ROLE` | Online | Peer side; selects peer mode. |
| `PBD_PEER_ROUTE` | Online | `relay` shows the Relay tag. `direct` to a loopback address says that the other game runs on this PC, so no key is needed. |
| `PBD_PEER_SESSION` | Online | Transport session tag. |
| `PBD_PEER_WAIT_MS` | Online | How long a frame waits for its newest input before it predicts, in milliseconds. 10 without it; 0 in a scripted run. |
| `PBD_PLAYER_PLATES` | Online | Display profiles for a direct match without a set. |
| `PBD_PRACTICE_BUTTON_MAP`, `PBD_PRACTICE_GLYPHS` | Practice, Replay | Practice button map and prompt glyphs. |
| `PBD_PRACTICE_DUMMY`, `PBD_PRACTICE_RESET`, `PBD_PRACTICE_REWIND`, `PBD_PRACTICE_ROLLING` | Practice | Dummy, reset, rewind and rolling-correction controls. Practice keeps rewind history without writing update or tick traces. |
| `PBD_PRACTICE_HINT` | Practice | 1 shows the opening hint. |
| `PBD_PRACTICE_STORE` | Practice | Saved recordings and settings. |
| `PBD_PREPARE_FOR` | Online, Spectate | `lobby` or `watch`: a hidden start compiles that mode's code. |
| `PBD_PRESENT_OUTPUT` | Online | Capture of up to 32 presented frames. |
| `PBD_QUIET_WINDOW` | Setup | 1 keeps the window off the screen and the game silent while it runs for the launcher alone. |
| `PBD_RANK_BADGES`, `PBD_RANK_NAMES` | Online, Practice, Replay | Rank badge folder; rank names. |
| `PBD_RANK_SCREENS` | Online | 1 drives the stock Ranked screens. |
| `PBD_RENDER_RESOLUTION` | Every game | Render size or scale. |
| `PBD_REPLAY_CONTROLS`, `PBD_REPLAY_VIEWER` | Replay | 1 in both turns on the viewer and its controls. |
| `PBD_REPLAY_SET` | Replay | Set score at the start of the game, for its score strip. JSON, see `core/replay/pbd_replay_set.cpp`. |
| `PBD_REPLAY_STANDBY`, `PBD_REPLAY_STANDBY_SHARED` | Replay | A replay game held before its file is bound. |
| `PBD_REPLAY_TAKEOVER`, `PBD_REPLAY_TAKE_SECONDS` | Replay | `fast` offers Take Control; how long a taken fighter is played. |
| `PBD_REPLAY_V2_GAME` | Replay | Replay file to play. |
| `PBD_REPLAY_V2_RECORD` | Online | 1 records each game. |
| `PBD_REPLAY_WITHHOLD_AT_RISK` | Online | 1 withholds a frame finished while a restore is pending. |
| `PBD_RESTORE_READBACK` | Online | Restore check: `off` or `first4`. |
| `PBD_ROUND_LIFECYCLE` | Practice, Spectate, Replay | 1 keeps one network identity across phases. |
| `PBD_SESSION` | Online, Practice, Customize, Spectate, Replay | 1 runs a session. |
| `PBD_SESSION_POLICY` | Online | `direct-v1` selects the direct policy. |
| `PBD_SESSION_EXIT_GATE` | Online sets, Spectate | Align loading-screen exits. |
| `PBD_SESSION_STAGE_SYNC` | Online, Spectate | Reseed before stage setup. |
| `PBD_SESSION_FAILSTOP` | Online, Replay | 1 watches whether the other PC is still there, and holds the game after the session's end until the program closes. |
| `PBD_SESSION_MASK_START` | Online | 1 masks the Start button. |
| `PBD_SESSION_START_SKIP` | Online, Spectate | 1 clears the mask and allows Start for intros and win poses. |
| `PBD_SESSION_MENU_HASH` | Online, Spectate, Replay | Menu-state hash mask. |
| `PBD_SET_CHANNEL`, `PBD_SET_BUILD`, `PBD_SET_COMPAT`, `PBD_SET_EMULATOR_SHA256` | Online | Lobby set folder; the build, family and emulator that the set must name. |
| `PBD_SETUP_CATALOGUE_OUTPUT` | Setup | Where Setup writes the costume catalogue. |
| `PBD_SOUND_OPTIONS` | Every game | The player's sound options. |
| `PBD_SPECTATOR_CHANNEL`, `PBD_SPECTATOR_STANDBY`, `PBD_SPECTATOR_FROM_START` | Spectate | Watcher folder, held watcher, start from the clean start. |
| `PBD_SPECTATOR_NATIVE_2`, `PBD_SPECTATOR_NATIVE_3` | Spectate | Start from a game-start capsule; paired with the players' start. |
| `PBD_STOP_FILE` | Online, Practice, Spectate | STOP file the session polls. |
| `PBD_THROW_BREAK` | Online | Throw break rule for a start without a bind. |
| `PBD_TICK_CAPTURE_THREADS` | Online | Checkpoint copy helpers, at most three. |
| `PBD_TICK_PROBE_PAGES`, `PBD_TICK_PROBE_OUTPUT` | Practice | Pages of a checkpoint; the folder of the run's records. |
| `PBD_TICK_EXCLUSIONS`, `PBD_TICK_UNDO_DENY`, `PBD_TICK_UNDO_ADMIT_IO_SPANS` | Practice | Ranges left out of a checkpoint, never watched, or watched. |
| `PBD_TICK_UNDO_CAPTURE` | Practice | `fault` capture. |
| `PBD_TICK_TRACE` | Online, Replay | Tick record path. |
| `PBD_TOUCHPAD_CLICK` | Every game | Touchpad click mapping. |
| `PBD_UPDATE_TAPE` | Online, Practice, Spectate, Replay | Session input sequence. Setting this or `PBD_UPDATE_TRACE` requests a rollback session. |
| `PBD_UPDATE_TRACE` | Online, Replay | Session update record path. Practice ignores this path. |
| `PBD_VOICE_CLAIM_LOCK` | Online, Practice, Spectate, Replay | 1 serializes voice claims. With this option on, a correction that would rewind another thread's voice claim ends the session to protect shared sound data. |
| `PBD_VOICE_TRACE` | Online | Voice record path. |

## Diagnostic build only

| Name | Meaning |
|---|---|
| `PBD_ANCHOR_DUMP` | Guest-memory snapshots at game and round anchors. |
| `PBD_BLACK_PROBE` | Record path for the brightness of the frames around a correction. |
| `PBD_BOOT_WITNESS`, `PBD_BOOT_WITNESS_DRAWS` | Boot record path; its draw observations (default on). |
| `PBD_EARLY_FLUSH_LIVE` | 0 hands each frame to the renderer after the game's vblank wait, not at its flip tail. |
| `PBD_DIAGNOSTIC_TEST_MODE`, `PBD_DIAGNOSTIC_TEST_SCALE` | 1 with a factor raises the size limits of diagnostic files. |
| `PBD_DIAGNOSTIC_TEST_FAIL_FILE`, `PBD_DIAGNOSTIC_TEST_FAIL_AFTER_BYTES` | Makes one diagnostic file fail after some bytes. |
| `PBD_FN_DISPATCH`, `PBD_FN_DISPATCH_SLOTS`, `PBD_FN_SKIP_TASKS` | Task dispatch probes and task skips. At a repeated site only the first listed slot is tried. |
| `PBD_FN_SKIP`, `PBD_FN_SKIP_GATE` | Runtime skips and their gates. |
| `PBD_FN_REGS` | Registers recorded with probe rows. |
| `PBD_HOST_FORCE` | `wine` forces the Wine host policy. |
| `PBD_INPUT_TRACE`, `PBD_INPUT_TRACE_MAX_EVENTS` | Pad read trace. |
| `PBD_NATIVE_CHECKPOINT_OUTPUT`, `PBD_NATIVE_PROBE_OUTPUT`, `PBD_NATIVE_PROBE_EVIDENCE` | A checkpoint saved for inspection and the records about it. |
| `PBD_ORDINARY_SCOPES`, `PBD_ORDINARY_CPU_SCOPES`, `PBD_ORDINARY_FIRST_COUNTER` | Timing scopes; CPU scopes; metrics of a loaded generation. |
| `PBD_PAD_SYNTH` | A seed: random directions and buttons in place of both pads. |
| `PBD_PRESENT_IDENTITY_FLIP`, `PBD_PRESENT_IDENTITY_COUNTER`, `PBD_PRESENT_IDENTITY_SEGMENT`, `PBD_PRESENT_IDENTITY_ANYTIME` | The one frame captured with its identity, next to `PBD_PRESENT_OUTPUT`. With `ANYTIME` set to 1 the capture can interrupt measurement. The header stays the same. |
| `PBD_PRESENT_TARGET_OFFSETS`, `PBD_PRESENT_TARGET_SEGMENT` | Frames of a session segment captured the same way. |
| `PBD_PRESENT_IDENTITY_QUEUE_TAG`, `PBD_PRESENT_TAG_TRACE` | 1 ties each flip to its frame of the session; the record of those ties. |
| `PBD_PRESENT_WAIT_TRACE` | Time from present return to the host observing wait completion. The queue can omit samples. |
| `PBD_REPLAY_CONTROL_TEST` | Scripted replay actions. |
| `PBD_REPLAY_END_INDEX`, `PBD_REPLAY_FAST_TO`, `PBD_REPLAY_FAST_RATE` | Replay end and fast-forward. |
| `PBD_REPLAY_EXACT` | 1 holds every frame to all of the recording's hashes. |
| `PBD_REPLAY_SKIP_DRAWS`, `PBD_REPLAY_VBLANK` | In a correction: skips draw calls; gives each frame its vertical blank. |
| `PBD_REPLAY_WITHHOLD_EXACT`, `PBD_RESTORE_SUSPEND` | Exact withholding of frames; restores with the other threads suspended. |
| `PBD_ROUND_TRANSITIONS` | 1 relaxes single-round boundary checks. |
| `PBD_SAVED_FIGHTER_PROBE_INDEX` | Saved-fighter inspection at an input index. |
| `PBD_SESSION_DUMP_MATCH`, `PBD_SESSION_MATCH_SNAPSHOT` | Full match dumps include rejected sound packets and Practice stage geometry in separate local files. Snapshot ranges also apply on replay refusal. |
| `PBD_SESSION_EXIT_GATE_LAG` | Gate lag. |
| `PBD_SESSION_REPLAY` | Plays a [session input script](compatibility-identifiers.md#input-files). |
| `PBD_SKIP_GUARD`, `PBD_SKIP_GUARD_RECORD` | 1 leaves a drawing routine out of a repeated frame only when the record of the live frame allows it; 1 only records. |
| `PBD_SPECTATOR_EXECUTED_TRACE` | Record of the inputs a watcher ran. |
| `PBD_SYNC_FRAME_COUNTER` | Initial frame counter for aligned starts. |
| `PBD_TEST_ANCHOR_PASTE` | Pastes a memory image at an anchor. |
| `PBD_TEST_REPLAY_V2_DIRECT_GAME`, `PBD_TEST_REPLAY_V2_RECORD_SOURCE` | Replay input alias; injected recording source. |
| `PBD_TEST_SKIP_GUARD_TAINT`, `PBD_TEST_SKIP_GUARD_MISSING` | Forced skip guard faults. |
| `PBD_TEST_STEER_STAGE` | Steers the stage select. |
| `PBD_TEST_VOICE_CLAIM_DELAY_US` | A slow voice claim. |
| `PBD_TICK_EFFECT_HASH` | Hashes of the memory near the effects in the tick rows; without an opponent they are on unless this is 0. |
| `PBD_TICK_HOLD_INDEX`, `PBD_TICK_HOLD_MS` | First of the two boundaries where a measured run holds the main thread, and how long. |
| `PBD_TICK_ROUNDTRIP`, `PBD_TICK_BRANCH_RAW` | Capture and restore round trip. |
| `PBD_TICK_CORRECT_AT`, `PBD_TICK_CORRECT_DEPTH`, `PBD_TICK_PREDICT_RAW` | One forced correction. |
| `PBD_TICK_ROLL_BEGIN`, `PBD_TICK_ROLL_END`, `PBD_TICK_ROLL_DELAY` | First and last step of repeated corrections, also in a match without `direct-v1`; how deep they go. |
| `PBD_TICK_DUMP_INDEX`, `PBD_TICK_LATE_INDEX` | Memory snapshots and late state at chosen ticks. |
| `PBD_TICK_RING`, `PBD_TICK_UNDO_ADMIT` | Checkpoint ring size; writes that are saved although a checkpoint leaves them out (`rsx_io`, `foreign`). |

## Build flag and replay refusal

Diagnostic actions require the CMake option `PBD_DIAGNOSTIC_BUILD` or MSBuild property `PbdDiagnosticBuild`, both off by default.
Both builds check the replay refusal list (`core/replay/pbd_replay_switches.h`). A listed switch blocks replay
unless `PBD_TEST_REPLAY_DIAGNOSTICS=1`.
