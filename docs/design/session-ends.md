# Session ends

In `rpcs3/Emu/PBD/emulator/rollback/`, see `session_runtime::finish()` in `pbd_rollback_session.cpp`
and `end_at_guard()` in `pbd_tick_call.h`.

Design goal — **A check may log. It ends a match only when the fight itself cannot go on.**

`finish()` keeps the first runtime cause. `session-ended.json` reports `reasonCode`, with `guardDetail` for some
`guard_failed` cases. A failure to save required output can replace the final reason with `output_failed`.
A setup refusal names the failed check.

`python -B tools/pbd_check_core.py` checks literal end codes, selected parser and wait reasons, and the spellings
in the first column. Add reasons passed through variables here as well.

Two ends carry a name from a longer list that is not repeated here: a watch held on standby can name the refusal of the
recorded game (`direct_match::refusal()`) or a field of its session file.

A game held on standby and not yet bound is out of sight, so it never opens a window or stays paused for one. A fatal error
or fatal log line (`fatal_error`), or a stop that does not finish (`stop_timeout`), tries to write `boot-refusal.json` with the
reason and the first line of the text, and the process exits with code 81. A bound game is handled as any other run.

| Name | What happened | Effect or context |
| --- | --- | --- |
| **Any session** | | |
| `update_limit` | The run reached the number of frames it has room for. | No room is left to hold another frame's input. |
| `output_failed` | A record, the set channel or the input history could not be written. | The run can no longer keep the history a rollback or the result needs. A set that is still playing keeps playing and is only logged. |
| `emulation_stopped` | The emulator is stopping. | There is no game any more. |
| `window_closed` | The player closed a held game or watch window. | Local window closed. |
| `hook_invalidated` | The hook at the frame boundary was removed. | The session no longer sees the game's frames. |
| `user_stopped` | A player or the launcher requested a stop. | The local session stops. |
| `match_ended` | The match is over. | Nothing is left to play. |
| `left_vs_mode` | The game went back to its title screen. | There is no fight and no menu that leads to one. |
| `lobby_set_ended` | The lobby ended the set. | The local session leaves that set. |
| `guard_failed` | A guard ended the run and its own name is in guardDetail. | See the guard's row. |
| `setup_failed` | Setup refused and gave no name. | The session never started. |
| `checkpoint_compatibility_mismatch` | The supplied checkpoint compatibility marker differs. | Run Setup again. |
| `original_stages_unavailable` | The local stage list could not be prepared. | Check the starting save. |
| `guest_call_thread_not_restored` | A sound setting call left the game's main thread in an unknown state. | The game cannot be run safely from that state. |
| `voice_lease_imbalance` | A sound voice was held at frame end or the count was inconsistent. | The voice ownership check failed. |
| `emulation_generation_changed` | The game was rebooted under the session. | Everything the session holds belongs to the old game. |
| `unexpected_input_stage` `invocation_stack_mismatch` `port_register_or_output_pointer_mismatch` `entry_caller_or_stack_mismatch` `latch_return_or_mapping_mismatch` | The game reached a point of its input code that the session does not know. | Input can no longer be placed in the game with certainty. |
| `entry_consumer_mismatch` `invocation_consumer_mismatch` `incomplete_ordered_ports` `native_raw_held_or_rising_mismatch` `stored_held_or_rising_mismatch` `entry_scene_mismatch` | The game read input, or changed scene, in a way the session did not supply. | The frame's input is not the agreed one. Where a round change allows it, this is logged and the run goes on. |
| `tick_witness_counter_mismatch` `tick_witness_fight_count` `tick_witness_not_exactly_one_tick` `tick_witness_counter_moved` | A frame did not advance the game by exactly one tick. | The frames of the two games can no longer be counted against each other. |
| `correction_frame_start_write_failed` `correction_undo_failed` `correction_restore_write_failed` `voice_restore_refused` `voice_foreign_claim_rewound` `ring_entry_missing` `locks_busy_before_restore` | A rollback could not put the game back. | The game holds predicted state that was wrong and cannot be taken out. |
| `battle_clock_anchor_unavailable` `battle_clock_read_before_anchor` `battle_clock_frame_start_site_mismatch` `battle_clock_gpu_load_site_mismatch` | The fight timer's clock could not be fixed for both games. | The two games would run the timer differently. |
| `throw_break_view_unreadable` `throw_break_view_changed` `throw_break_write_failed` `throw_break_step_repeated` `throw_break_rule_retired` `throw_break_lookahead_unset` `throw_break_lookahead_change_pending` `throw_break_source_missing` `throw_break_model_mismatch` | The throw break rule could not be applied to a frame. | The two games, or a game and its recording, would resolve the throw differently. |
| `counter_safety_ceiling` `stale_or_unclaimed_boundary` `unpublished_practice_row` | Practice's rolling frame history has no safe place for the next frame. | The frame cannot be recorded or rolled back. |
| `game_stall_timeout` | No eligible battle boundary arrived before the watchdog deadline. | The peer was still heard. |
| **Online match** | | |
| `peer_silence_timeout` | The receiver saw no qualifying peer activity in time. | The silence limit expired. |
| `peer_recovery_timeout` | The connection did not recover before the deadline. | The recovery wait expired. |
| `peer_session_ended` | The other PC said it ended its session. | The local session stops on the peer's end message. |
| `peer_hold_timeout` | A frame's input from the other PC did not arrive in time. | The fight cannot run past the inputs it has. |
| `peer_correction_beyond_ring` | A correction is older than the saved frames. | The game cannot be put back far enough. |
| `peer_confirmed_state_mismatch` | The two games reached different states from the same input. | The two players are no longer in the same fight. |
| `peer_auth_write_failed` | The game could not sign an outgoing message. | The send failed. |
| `peer_auth_key_unavailable` `peer_auth_set_mismatch` | The next set's key is unavailable or belongs to another set. | The game cannot authenticate peer traffic for that set. |
| `peer_bad_delay_announce` `peer_bad_tick` `peer_history_window_invalid` `peer_conflicting_duplicate` | The other PC sent data that cannot be right, such as two inputs for one frame. | No frame built on it can be agreed. |
| `peer_delay_announce_missing` | The input delay was never announced. | The two games cannot agree when input takes effect. |
| `session_segment_mismatch` `session_segment_index_invalid` `session_segment_counter_invalid` `session_barrier_after_misprediction` `session_segment_lost` `session_barrier_timeout` `session_generator_sync` `session_segment_state_mismatch` `session_stage_mismatch` | The segment barrier failed. | Check the scene, boundary, counters and digests for the reported segment. |
| `session_exit_gate_timeout` | Remote readiness was not confirmed in time. | The loading gate timed out. |
| `sync_frame_counter_read_failed` | The game's frame counter could not be read. | The frames of the two games cannot be matched. |
| `character_rule_unverified` `character_rule_panel_sync` | The character rule could not be applied to the game. | The two games would not offer the same characters. |
| `continuation_counter_unreadable` `continuation_set_end_mismatch` `repick_tables_unreadable` `rematch_load_refused` `continuation_sample_missing` `continuation_record_refused` `lobby_next_game_refused` `lobby_rematch_load_failed` `lobby_repick_refused` | The next game or set could not be prepared or loaded. | There is no next fight to run. |
| `selection_state_unreadable` `lobby_selection_refused` `lobby_selection_timer_refused` `selection_timer_unavailable` `selection_costume_masked` `selection_binary_mismatch` `selection_table_unverified` `selection_menu_visible` | The character or stage select could not be steered or verified. | The two games could not be given the same picks. |
| `direct_start_unverified` `lobby_set_start_refused` | The set could not be started from the lobby's picks. | The first fight never began. |
| `lobby_lifecycle_refused` | The record of the set's results refused what the game showed. In a fight under way this ends the session only once that fight is left. | The set cannot record another result, and no fight is running. |
| `invalid_command` `stream_status_not_applied` `menu_command_not_acknowledged` | A command from the launcher could not be read, applied or answered. | The set cannot be taken on or closed. A game still being played is played to its end first where the command allows it. |
| **Spectate** | | |
| `spectator_buffer_timeout` | No input to play arrived within the wait, and the source never reported that it was waiting. | There is nothing left to show. The players' match goes on. |
| `spectator_source_stalled` | The source said it was waiting for input and then stopped reporting. | There is nothing left to show. The players' match goes on. |
| `spectator_completed_row_unverified` | A finished frame did not match the players' record. | The watched fight would not be the players' fight. |
| `spectator_peer_sync_hash_mismatch` `spectator_round_unreadable` `spectator_intro_unverified` `native_scene_or_boundary_mismatch` `natural_vs_init_transition_invalid` `natural_end_unverified` `spectator_control_refused` `spectator_rematch_unverified` `spectator_input_refused` `spectator_direct_start_unverified` `capsule_native_anchor_unavailable` | The watched game left the players' record or could not follow it. | What it would show is not their fight. |
| `clean_start_unverified` `standby_bind_conflict` `spectator_manifest_invalid` `spectator_seed_bind_failed` `spectator_standby_presentation_conflict` `spectator_standby_conflict` `spectator_keyed_draws_mismatch` `spectator_input_policy_mismatch` | A game held for watching could not be bound to the set. | Watching never began. No match is touched. |
| `report_publish_failed` | A watch report could not be published. | This can occur at startup, during playback or at the end. |
| **Replay** | | |
| `custom_catalogue_rejected` | A requested costume needs a verified catalogue and none is available. | The session stops before accepting an unverified costume. |
| `direct_replay_scene_unreadable` `direct_replay_input_refused` `direct_replay_start_refused` `direct_replay_peer_sync_mismatch` | The replayed game could not be started or left its recording. | The recorded input no longer fits the game. |
| `replay_start_unreadable` `replay_start_in_battle` `replay_start_timeout` `replay_start_exception` `replay_start_conflict` | Replay startup could not be verified or completed. | Check the start condition and log. |
| `replay_standby_presentation_conflict` `replay_standby_report_failed` `replay_standby_generation` `replay_standby_checkpoint` `replay_standby_emulator` `replay_standby_recipe` `replay_standby_bind_invalid` | A game held for a replay could not be bound to it. | The replay never began. |
| `anchor_allocation_failed` `anchor_read_failed` `checkpoint_decode_failed` `rolling_anchor_metadata_unavailable` `anchor_missing` `direct_replay_cursor_unavailable` `scene_unreadable` `session_changed` `battle_clock_changed` `mapping_changed` `lifecycle_syscall` `generator_epoch_changed` `journal_full` `journal_page_unmapped` `journal_plan_allocation_failed` `writer_busy` `render_busy` `guest_locks_busy` `voice_history_changed` `restore_write_failed` `static_readback_failed` `direct_replay_cursor_restore_failed` `frame_start_write_failed` `writer_rewind_timeout` `rolling_branch_refused` | Takeover or rewind could not restore the selected moment. | A refusal before the first write leaves play intact. A failed write can leave a partial restore. |
| **Practice** | | |
| `practice_start_timeout` | Practice's first fight did not start in time. | Practice never began. |
| **Measurement runs only** | | |
| `saved_fighter_probe_failed` `roundtrip_repeat_entry` `roundtrip_restore_write_failed` `branch_second_restore_rejected` | A measurement the harness asked for failed. | A player's session has none of these measurements switched on. |
| **Start** | | |
| `peer_address_not_ascii` `peer_wait_ms_invalid` `peer_parameter_invalid` `peer_opponent_delay_invalid` `peer_input_delay_invalid` `peer_seat_delay_invalid` | The address contains a non-ASCII character or a peer setting failed to parse or fell outside its range. | The peers have no valid starting settings. |
| `saved_fighter_probe_index_invalid` `tick_rolling_parameter_missing` `tick_rolling_parameter_invalid` `tick_correct_at_invalid` `tick_correct_depth_invalid` `tick_predict_raw_invalid` | A diagnostic probe, rolling delay or forced correction has a missing or invalid parameter. | The requested measurement cannot start. |
| `session_start_timeout` | The start deadline expired before options were compared. | Start agreement is missing. |
| `session_start_state_mismatch` `session_options_mismatch` `session_setup_unreadable` `match_controller_wait_timeout` `match_controller_wait_cancelled` | Start state or settings could not be verified, or the controller wait timed out or was cancelled. | The match cannot begin. |
| `setup_guard_failed` `setup_path_allocation_or_worker_failure` | Setup failed. | The session never started. |
| `missing_pbd_update_trace` `missing_pbd_update_tape` | A file the launch must name was not named. | The session never started. |
| `update_tape_field_count` `update_tape_number_invalid` `update_tape_not_ascii` `update_tape_header_invalid` `update_tape_count_missing` `update_tape_count_invalid` `update_tape_row_invalid` `update_tape_index_out_of_range` `update_tape_mask_invalid` `update_tape_index_order` `update_tape_empty` `update_tape_not_neutral_at_end` | The input script (`PBD_UPDATE_TAPE`) is not in its format. | The session has no input history to run from. |
| `local_standby_channel_invalid` `local_standby_mode_invalid` `local_standby_start_unverified` `local_standby_pause_failed` `local_standby_report_failed` `local_activation_invalid` `local_activation_mismatch` `local_presentation_bind_failed` `local_activation_read_failed` `local_standby_failed` | A game held for Practice or a replay could not be activated. | It never started. |
| `match_standby_cancelled` `match_standby_pause_failed` `match_standby_report_failed` `watch_standby_report_failed` `watch_bind_conflict` `watch_bind_invalid` `watch_seed_bind_failed` `watch_presentation_bind_failed` `match_bind_read_failed` `match_bind_setup_failed` `match_bind_unverified` `match_seed_bind_failed` `match_bind_set_mismatch` `match_presentation_bind_failed` `match_bind_report_failed` `match_activation_cancelled` `match_activation_mismatch` `match_activation_timeout` | A game held for a match could not be bound or activated. | The match never began. |
| `compiled_peer_requires_capture` `continuous_peer_requires_session` `long_history_requires_peer_session` `long_history_requires_session` `match_standby_auth_required` `match_standby_directory_invalid` `match_standby_policy_invalid` `match_standby_stop_file_required` `peer_address_invalid` `peer_address_too_long` `peer_auth_contract_invalid` `peer_auth_key_missing` `peer_auth_pipe_invalid` `peer_auto_delay_invalid` `peer_bind_failed` `peer_delay_floor_invalid` `peer_delay_locked_invalid` `peer_fight_start_invalid` `peer_forbids_practice` `peer_local_pad_tape_invalid` `peer_max_prediction_invalid` `peer_nonblocking_failed` `peer_parameter_missing` `peer_parameters_invalid` `peer_requires_ring_without_rolling` `peer_self_endpoint` `peer_session_invalid` `peer_socket_failed` `peer_socket_startup_failed` `peer_v6only_failed` `restore_readback_invalid` `stop_file_path_invalid` | Online settings, credentials, address or socket setup failed. | The session did not start. |
| `cold_match_presentation_bind_failed` `lobby_emulator_build_mismatch` `lobby_manifest_invalid` `lobby_session_unverified` | The lobby set's file, build or picture was refused. | The set cannot start. |
| `fast_takeover_requires_replay_or_practice_session` `replay_capture_policy_conflict` `replay_capture_requires_trace_directory` `replay_control_directory_not_absolute` `replay_control_test_invalid` `replay_controls_need_probe_dir` `replay_end_index_invalid` `replay_fast_rate_invalid` `replay_fast_to_invalid` `replay_standby_conflict` `replay_take_seconds_invalid` `replay_takeover_invalid` `replay_vblank_requires_ring` `session_replay_invalid` `session_replay_short_read` `session_replay_too_large` `session_replay_unreadable` | A replay's settings or file were refused. | The replay cannot start. |
| `session_replay_bad_header` `session_replay_invalid_row` `session_replay_empty` | The [session input script](session-input-records.md) has a bad header, an invalid row or no inputs. | The script cannot start. |
| `game_overlay_requires_session_directory` `practice_button_map_invalid` `practice_dummy_invalid` `practice_dummy_requires_local_practice` `practice_glyphs_invalid` `practice_invalid` `practice_needs_record_directory` `practice_requires_local_session` `practice_rolling_requires_isolated_ordinary_practice` `session_menu_hash_invalid` | Practice's or the menu's settings were refused. | The session cannot start. |
| `fixture_counter_invalid` `fixture_player_hash_invalid` `fixture_scenes_invalid` `initial_consumer_mismatch` `initial_mapping_pointer_mismatch` `initial_mapping_table_mismatch` `initial_masks_mismatch` `initial_player_hash_mismatch` `initial_player_read_failed` `initial_scene_mismatch` `input_code_hash_mismatch` `input_code_read_failed` `session_start_in_battle` `session_start_state_unreadable` | The game was not in the state the session starts from. | The first frame would not be the expected one. |
| `bad_match_snapshot_range` `battle_clock_frequency_invalid` `battle_clock_invalid` `cannot_create_tick_correction_exclusively` `cannot_create_tick_trace_exclusively` `cannot_create_update_trace_exclusively` `cannot_read_update_tape` `compiled_rolling_requires_capture` `compiled_roundtrip_requires_capture` `correction_requires_battle_clock` `fast_takeover_requires_fault_probe_without_ring` `fast_takeover_requires_session_undo_admit_spans` `header_write_failed` `missing_original_dispatch_handler` `session_exit_gate_lag_invalid` `session_platform_not_available` `session_policy_invalid` `session_policy_memory_conflict` `session_ready_publication_failed` `session_renderer_missing` `session_requires_round_lifecycle` `sha256_failed` `sync_frame_counter_invalid` `sync_frame_counter_write_failed` `throw_break_switch_invalid` `tick_branch_raw_invalid` `tick_branch_requires_roundtrip` `tick_capture_threads_invalid` `tick_correction_requires_ring_without_roundtrip` `tick_correction_window_invalid` `tick_dump_index_invalid` `tick_dump_requires_probe` `tick_header_write_failed` `tick_hold_index_invalid` `tick_hold_ms_invalid` `tick_late_index_invalid` `tick_late_probe_requires_probe` `tick_probe_pages_invalid` `tick_probe_pages_short` `tick_probe_pages_unsorted` `tick_probe_paths_invalid` `tick_ring_requires_probe_pages` `tick_ring_size_invalid` `tick_rollback_requires_static_interpreter_or_compiled_capture` `tick_rolling_requires_ring_without_roundtrip_or_late_probe` `tick_rolling_window_invalid` `tick_roundtrip_requires_probe` `tick_trace_requires_absolute_new_path` `tick_undo_admit_invalid` `tick_undo_admit_io_spans_invalid` `tick_undo_capture_invalid` `tick_undo_deny_empty` `undo_deny_module_data_not_found` `undo_host_page_size` `update_tape_changed_or_short_read` `update_tape_exceeds_64kib` `update_tape_requires_absolute_path` `update_trace_requires_absolute_new_path` | A session, recording or diagnostic setting was refused, or a file could not be opened. | The session never started. |
