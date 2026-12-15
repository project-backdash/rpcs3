// The rollback session's diagnostic extension. Only diagnostic builds compile this file.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/session/pbd_diagnostic_harness.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

void pbd::session_runtime::diagnostic_hooks::configure_input_options(rollback_engine& engine)
{
	const auto index = [&](const char* name, const char* message) -> std::optional<u32>
	{
		const auto text = engine.configuration.find_native(name);
		if (!text || !*text)
			return std::nullopt;
		u32 value = 0;
		require(pbd::env::parse_u32_decimal(text, value) && value < engine.input_sequence.size(), message);
		return value;
	};
	if (const auto start = index("PBD_UPDATE_START_INDEX", "update_start_index_invalid"))
	{
		require(*start >= 1, "update_start_index_invalid");
		engine.start_index = *start;
	}
	engine.diagnostic.saved_fighter_index = index("PBD_SAVED_FIGHTER_PROBE_INDEX", "saved_fighter_probe_index_invalid");
}

void pbd::session_runtime::diagnostic_hooks::configure_checkpoints(rollback_engine& engine)
{
	if (switch_is(pbd::diagnostic_harness::find_native(engine.configuration, "PBD_TICK_ROUNDTRIP"), "1"))
	{
		require(engine.checkpoint.capture_tick_state && pbd::session_mode::measured(), "tick_roundtrip_requires_probe");
		engine.diagnostic.roundtrip.clock.reserve(64);
		engine.diagnostic.roundtrip.active = true;
	}
	if (const auto branch = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_TICK_BRANCH_RAW"); branch && *branch)
	{
		require(engine.diagnostic.roundtrip.active, "tick_branch_requires_roundtrip");
		u32 value = 0;
		require(pbd::env::parse_u32_decimal(branch, value) && value <= 0xffff, "tick_branch_raw_invalid");
		engine.diagnostic.roundtrip.branch_raw = static_cast<u16>(value);
		engine.diagnostic.roundtrip.branch = true;
	}
	if (const auto dumps = engine.configuration.find_native("PBD_TICK_DUMP_INDEX"); dumps && *dumps)
	{
		require(engine.checkpoint.capture_tick_state, "tick_dump_requires_probe");
		auto& indices = engine.checkpoint.dump_indices;
		for (pbd::env::native_string_view rest(dumps);;)
		{
			const auto comma = rest.find(L',');
			u32 value = 0;
			require(indices.size() < 8 && pbd::env::parse_u32_decimal(rest.substr(0, comma), value) && value > 0 &&
						value < engine.input_sequence.size() && std::find(indices.begin(), indices.end(), value) == indices.end(),
				"tick_dump_index_invalid");
			indices.push_back(value);
			if (comma == pbd::env::native_string_view::npos)
				break;
			rest.remove_prefix(comma + 1);
		}
	}
	if (const auto late = engine.configuration.find_native("PBD_TICK_LATE_INDEX"); late && *late)
	{
		require(engine.checkpoint.capture_tick_state, "tick_late_probe_requires_probe");
		u32 value = 0;
		require(pbd::env::parse_u32_decimal(late, value) && value > engine.checkpoint.tick_hold_index + 1 && value < engine.input_sequence.size(),
			"tick_late_index_invalid");
		engine.checkpoint.late_index = value;
	}
}

void pbd::session_runtime::diagnostic_hooks::configure_frame_counter(rollback_engine& engine)
{
	// Writes the game's frame counter at the first boundary. Offline match and round starts reseed the shared random
	// generators from it, and two independently made savestates differ there; this aligns them.
	if (const auto text = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_SYNC_FRAME_COUNTER"); text && *text)
	{
		u32 before = 0;
		u32 value = 0;
		require(pbd::env::parse_u32(text, value), "sync_frame_counter_invalid");
		require(read_word(pbd::supported_game::frame_counter, before), "sync_frame_counter_read_failed");
		be_t<u32> word = value;
		require(vm::try_access(pbd::supported_game::frame_counter, &word, sizeof(word), true), "sync_frame_counter_write_failed");
		pbd_session_log.warning("session sync: frame counter 0x%x %u -> %u at the first boundary", pbd::supported_game::frame_counter, before, value);
	}
}

void pbd::session_runtime::diagnostic_hooks::configure_ledger(rollback_engine& engine)
{
	if (const auto delay = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_TICK_ROLL_DELAY"); delay && *delay)
	{
		const auto number = [&](const char* name)
		{
			const auto text = pbd::diagnostic_harness::find_native(engine.configuration, name);
			require(text && *text, "tick_rolling_parameter_missing");
			u32 value = 0;
			require(pbd::env::parse_u32_decimal(text, value) && value <= 0xffff, "tick_rolling_parameter_invalid");
			return value;
		};
		auto& d = engine.diagnostic;
		d.roll_delay = number("PBD_TICK_ROLL_DELAY");
		d.roll_begin = number("PBD_TICK_ROLL_BEGIN");
		d.roll_end = number("PBD_TICK_ROLL_END");
		require(!engine.checkpoint.ring.empty() && !d.roundtrip.active && !engine.checkpoint.late_index, "tick_rolling_requires_ring_without_roundtrip_or_late_probe");
		require(d.roll_delay >= 1 && d.roll_delay <= 8 && d.roll_delay < engine.checkpoint.ring.size() && d.roll_begin > engine.checkpoint.tick_hold_index + 1 + d.roll_delay &&
					d.roll_begin + d.roll_delay <= d.roll_end && d.roll_end + d.roll_delay <= engine.extent(),
			"tick_rolling_window_invalid");
		require(engine.correction.open_journal(engine.checkpoint.capture_directory), "cannot_create_tick_correction_exclusively");
		engine.correction.active = true;
	}
}

bool pbd::session_runtime::diagnostic_hooks::configure_legacy_peer_window(rollback_engine& engine, peer_match& match)
{
	// The window a peer session used before the direct policy: corrections from PBD_TICK_ROLL_BEGIN, lockstep again from
	// PBD_TICK_ROLL_END (zero keeps the window open).
	const auto number = [&](const char* name)
	{
		const auto text = pbd::diagnostic_harness::find_native(engine.configuration, name);
		require(text && *text, "peer_parameter_missing");
		u32 value = 0;
		require(pbd::env::parse_u32_decimal(text, value) && value <= 0x7fff0000u, "peer_parameter_invalid");
		return value;
	};
	match.peer.window_begin = number("PBD_TICK_ROLL_BEGIN");
	const u32 end = number("PBD_TICK_ROLL_END");
	require(!end || (match.peer.window_begin + match.peer.delay <= end && end + match.peer.delay < engine.extent()), "peer_parameters_invalid");
	engine.diagnostic.peer_window_end = end;
	return true;
}

void pbd::session_runtime::diagnostic_hooks::configure_correct_at(rollback_engine& engine, peer_match& match)
{
	if (const auto at = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_TICK_CORRECT_AT"); at && *at)
	{
		require(!engine.checkpoint.ring.empty() && !experiment_active(engine) && !match.peer.enabled, "tick_correction_requires_ring_without_roundtrip");
		const auto number = [&](const char* name, u32 max, const char* message)
		{
			const auto text = pbd::diagnostic_harness::find_native(engine.configuration, name);
			require(text && *text, message);
			u32 value = 0;
			require(pbd::env::parse_u32_decimal(text, value) && value <= max, message);
			return value;
		};
		engine.correction.at = number("PBD_TICK_CORRECT_AT", 0xffff, "tick_correct_at_invalid");
		engine.correction.depth = number("PBD_TICK_CORRECT_DEPTH", 8, "tick_correct_depth_invalid");
		engine.diagnostic.predict_raw = static_cast<u16>(number("PBD_TICK_PREDICT_RAW", 0xffff, "tick_predict_raw_invalid"));
		require(engine.correction.depth >= 1 && engine.correction.depth < engine.checkpoint.ring.size() &&
					engine.correction.at > engine.checkpoint.tick_hold_index + 1 + engine.correction.depth && engine.correction.at < engine.input_sequence.size() &&
					(!engine.checkpoint.late_index || engine.checkpoint.late_index > engine.correction.at),
			"tick_correction_window_invalid");
		require(engine.correction.open_journal(engine.checkpoint.capture_directory), "cannot_create_tick_correction_exclusively");
		engine.correction.active = true;
	}
}

void pbd::session_runtime::diagnostic_hooks::validate(const rollback_engine& engine, bool capture)
{
	// Round trips restore at input dispatch, where compiled code discards cached registers; rolling uses the correction's
	// restore. Under LLVM both need write capture.
	require(capture || !engine.diagnostic.roundtrip.active, "compiled_roundtrip_requires_capture");
	require(capture || !engine.diagnostic.roll_delay, "compiled_rolling_requires_capture");
}

const char* pbd::session_runtime::diagnostic_hooks::open_spectator_trace(spectator_state& spectator)
{
	if (const auto* trace = pbd::env::find("PBD_SPECTATOR_EXECUTED_TRACE"); trace && *trace)
	{
		const std::filesystem::path path(trace);
		if (!path.is_absolute())
			return "spectator_executed_trace_invalid";
		const auto utf8 = path.u8string();
		if (!spectator.execution_file.open(std::string(utf8.begin(), utf8.end()), fs::write_new + fs::isfile))
			return "spectator_executed_trace_collision";
	}
	return nullptr;
}

bool pbd::session_runtime::diagnostic_hooks::experiment_active(const rollback_engine& engine)
{
	return engine.diagnostic.roundtrip.active || engine.diagnostic.roll_delay;
}

bool pbd::session_runtime::diagnostic_hooks::saved_fighter_probe(boundary& call)
{
	auto& engine = call.engine;
	auto& match = call.match;
	if (!engine.diagnostic.saved_fighter_index || call.pc != pcs[0] || engine.update_active || engine.reexecution.active ||
		engine.next_index != *engine.diagnostic.saved_fighter_index)
		return false;
	// Checks a genuinely played saved-fighter entry. It never edits RAM or the save, and never marks its checkpoint as the
	// launcher's start state.
	pbd::replay_carry::vs_match_history history;
	u32 mode = 0;
	bool valid = engine.session.enabled && match.peer.enabled && !match.lobby.set && !pbd::character_rule::banned(engine.generation) &&
	             engine.session.matches > 0 && read_word(pbd::supported_game::game_mode_address, mode) && mode == 4;
	u32 scene = 0, subscene = 0;
	valid = valid && read_word(pbd::supported_game::scene_address, scene) && scene == 3 &&
	        read_word(pbd::supported_game::subscene_address, subscene) && subscene == 44 &&
	        pbd::replay_carry::read_vs_match_history(call.ppu, engine.generation, history) && history.completed_games > 0;
	for (u32 side = 0; side < 2; ++side)
	{
		u32 row = 0, cursor = 0, state = 0, last = 0;
		valid = valid && read_word(game_address::selected_rows[0] + side * 4, row) && row >= 81 && row <= 83 &&
		        read_word(game_address::select_record(side), cursor) && cursor == 35 &&
		        read_word(game_address::select_record(0) + game_address::select_state + side * game_address::select_player_stride, state) && (state >> 24) == 3 &&
		        read_word(game_address::save_last_characters[0] + side * 4, last);
		pbd_session_log.notice("Played saved-fighter probe: side=%u previousRow=%u cursor=%u state=%u savedLast=%u completedGames=%u verified=%u",
			side, row, cursor, state >> 24, last, history.completed_games, valid ? 1u : 0u);
	}
	if (!valid)
	{
		call.finish(guard_failed);
		engine.in_callback.store(false);
		return true;
	}
	call.finish(user_stopped);
	Emu.CallFromMainThread([]
		{
			Emu.PBDInspectCheckpoint();
		});
	engine.in_callback.store(false);
	return true;
}

update_sample* pbd::session_runtime::diagnostic_hooks::repeat_sample(rollback_engine& engine)
{
	return engine.reexecution.active && !engine.correction.active ? &engine.diagnostic.roundtrip.repeat_row : nullptr;
}

bool pbd::session_runtime::diagnostic_hooks::repeat_entry(tick_dispatch& tick)
{
	// The repeated tick ends at the input stages; reaching the next entry means the repeat ran away.
	if (tick.engine.reexecution.active && !tick.engine.correction.active && !tick.playback.takeover.bridge.active)
	{
		tick.fail("roundtrip_repeat_entry");
		return true;
	}
	return false;
}

bool pbd::session_runtime::diagnostic_hooks::hold_allowed(const rollback_engine& engine)
{
	return engine.diagnostic.roundtrip.phase < 2;
}

void pbd::session_runtime::diagnostic_hooks::hold_probe(tick_dispatch& tick, const char* phase)
{
	auto& engine = tick.engine;
	if (!engine.checkpoint.capture_tick_state)
		return;
	const u32 index = tick.index;
	auto& ppu = tick.ppu;
	try
	{
		const auto begun = session_clock::now();
		std::vector<u8> bytes(engine.checkpoint.checkpoint_pages.size() * 4096ull);
		u32 unreadable = 0;
		for (usz i = 0; i < engine.checkpoint.checkpoint_pages.size(); i++)
			unreadable += !vm::try_access(engine.checkpoint.checkpoint_pages[i], bytes.data() + i * 4096, 4096, false);
		std::string lwmutexes;
		for (u32 address : sampled_lwmutexes)
		{
			std::array<be_t<u32>, 5> w{};
			const bool read = vm::try_access(address, w.data(), sizeof(w), false);
			if (!lwmutexes.empty())
				lwmutexes += ',';
			lwmutexes += fmt::format("[%u,%s,%u,%u,%u,%u,%u]", address, json_bool(read), u32{w[0]}, u32{w[1]}, u32{w[2]}, u32{w[3]}, u32{w[4]});
		}
		bool mutex_read = false, mutex_waiters = false;
		u32 mutex_owner = 0, mutex_locks = 0;
		if (auto* mutex = idm::check_unlocked<lv2_obj, lv2_mutex>(sampled_mutex_id))
		{
			std::shared_lock object_lock(mutex->mutex, std::try_to_lock);
			if (object_lock.owns_lock())
			{
				const auto control = mutex->control.load();
				mutex_owner = control.owner;
				mutex_waiters = control.sq != nullptr;
				mutex_locks = mutex->lock_count.load();
				mutex_read = true;
			}
		}
		const u64 capture_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begun).count();
		const auto stem = engine.checkpoint.capture_directory / fmt::format("tick-probe-%u-%s", index, phase);
		const auto bin_utf8 = std::filesystem::path(stem.wstring() + L".bin").u8string();
		pbd::diagnostic_output out(std::string(bin_utf8.begin(), bin_utf8.end()), fs::write_new + fs::isfile);
		bool written = !!out;
		const u32 count = static_cast<u32>(engine.checkpoint.checkpoint_pages.size());
		const u32 cr = ppu.cr.pack();
		const std::array<u8, 4> xer{u8{ppu.xer.so}, u8{ppu.xer.ov}, u8{ppu.xer.ca}, ppu.xer.cnt};
		written = written && out.write("DRTPB001", 8) == 8 && out.write(&index, 4) == 4 && out.write(&count, 4) == 4 &&
		          out.write(engine.checkpoint.checkpoint_pages.data(), count * 4ull) == count * 4ull && out.write(bytes.data(), bytes.size()) == bytes.size() &&
		          out.write(ppu.gpr, sizeof(ppu.gpr)) == sizeof(ppu.gpr) && out.write(ppu.fpr, sizeof(ppu.fpr)) == sizeof(ppu.fpr) &&
		          out.write(ppu.vr, sizeof(ppu.vr)) == sizeof(ppu.vr) && out.write(&cr, 4) == 4 && out.write(&ppu.lr, 8) == 8 &&
		          out.write(&ppu.ctr, 8) == 8 && out.write(xer.data(), 4) == 4 && out.write(&ppu.cia, 4) == 4;
		const auto row = fmt::format(
			"{\"type\":\"probe\",\"index\":%u,\"phase\":\"%s\",\"pages\":%u,\"unreadable_pages\":%u,\"capture_ns\":%u,\"written\":%s,"
			"\"lwmutex\":[%s],\"mutex\":{\"id\":%u,\"read\":%s,\"owner\":%u,\"waiters\":%s,\"lock_count\":%u},\"owner_id\":%u,\"cia\":%u}\n",
			index, phase, count, unreadable, capture_ns, json_bool(written), lwmutexes, sampled_mutex_id, json_bool(mutex_read),
			mutex_owner, json_bool(mutex_waiters), mutex_locks, ppu.id, ppu.cia);
		const auto json_utf8 = std::filesystem::path(stem.wstring() + L".json").u8string();
		pbd::diagnostic_output json(std::string(json_utf8.begin(), json_utf8.end()), fs::write_new + fs::isfile);
		if (json)
			json.write(row.data(), row.size());
	}
	catch (...)
	{
		pbd_session_log.error("Tick probe capture failed at %u (%s).", index, phase);
	}
}

namespace
{
	void write_roundtrip_record(const std::filesystem::path& directory, const std::string& text)
	{
		const auto path = (directory / "tick-roundtrip.json").u8string();
		pbd::diagnostic_output out(std::string(path.begin(), path.end()), fs::write_new + fs::isfile);
		if (out)
			out.write(text.data(), text.size());
	}
} // namespace

void pbd::session_runtime::diagnostic_hooks::resume_repeat(tick_dispatch& tick)
{
	auto& engine = tick.engine;
	auto& match = tick.match;
	auto& roundtrip = tick.engine.diagnostic.roundtrip;
	write_context(tick.ppu, roundtrip.context_n);
	engine.previous_held = roundtrip.previous_held_n;
	// Discard the undone N+1 entry; the update trace keeps the first row N.
	tick.row = {};
	engine.update_active = false;
	roundtrip.repeat_row = {};
	roundtrip.repeat_row.entry_seen = true;
	roundtrip.repeat_row.entry_r1 = tick.ppu.gpr[1];
	roundtrip.repeat_row.before_read = true;
	roundtrip.repeat_row.before_counter = roundtrip.counter_n;
	engine.reexecution.index = tick.index - 1;
	engine.reexecution.active = true;
	g_pbd_replay_timing.store(true, std::memory_order_relaxed);
	g_pbd_replay_frame.store(!match.peer.enabled || (engine.correction.withhold_exact && engine.correction.replay_skip_draws), std::memory_order_relaxed);
	engine.pacing.skip_draws.store(engine.correction.replay_skip_draws ? 1u : 0u, std::memory_order_relaxed);
	engine.stage = 1;
	pbd::ordinary_metrics::rewind_frames(roundtrip.counter_n);
	// The re-executed tick presents one more guest flip; keep flip indices aligned to game frames.
	pbd::frame_presentation::flip_base.fetch_sub(1, std::memory_order_release);
	pbd::frame_presentation::mark_input(roundtrip.counter_n);
	roundtrip.clock_replay = 0;
}

bool pbd::session_runtime::diagnostic_hooks::restore_hold_origin(tick_dispatch& tick)
{
	auto& engine = tick.engine;
	auto& roundtrip = tick.engine.diagnostic.roundtrip;
	const u32 index = tick.index;
	if (roundtrip.active && index == engine.checkpoint.tick_hold_index && roundtrip.phase == 0)
	{
		// The verification snapshot at boundary N: tick write set, owner context and the session's input state.
		roundtrip.snapshot_ok = read_pages(engine.checkpoint.checkpoint_pages, roundtrip.pages_n);
		roundtrip.context_n = read_context(tick.ppu);
		roundtrip.previous_held_n = engine.previous_held;
		roundtrip.counter_n = tick.row.before_counter;
		roundtrip.clock.clear();
		if (roundtrip.snapshot_ok)
		{
			// Identity restore: write the snapshot back at the same boundary, then read it back.
			std::vector<u8> readback;
			roundtrip.identity_ok = engine.checkpoint.memory.write_pages_voice_guarded(tick.ppu, engine.checkpoint.checkpoint_pages, roundtrip.pages_n, roundtrip.identity_written) &&
			                        read_pages(engine.checkpoint.checkpoint_pages, readback);
			if (roundtrip.identity_ok)
				static_cast<void>(engine.checkpoint.memory.byte_differences(engine.checkpoint.checkpoint_pages, roundtrip.pages_n, readback, roundtrip.identity_diff, roundtrip.identity_diff_excluded));
			roundtrip.identity_context_equal = context_differences(roundtrip.context_n, read_context(tick.ppu)).empty();
		}
		roundtrip.phase = roundtrip.snapshot_ok ? 1 : 3;
		if (!roundtrip.snapshot_ok)
			write_roundtrip_record(engine.checkpoint.capture_directory, "{\"schema\":1,\"source\":\"tick_roundtrip_stage_b\",\"restored\":false,\"reason\":\"snapshot_read_failed\"}\n");
	}
	if (roundtrip.active && index == engine.checkpoint.tick_hold_index + 1 && roundtrip.phase == 1)
	{
		const auto restore_begin = session_clock::now();
		roundtrip.locks_free = guest_locks_free();
		const bool s1_ok = read_pages(engine.checkpoint.checkpoint_pages, roundtrip.pages_s1);
		roundtrip.context_s1 = read_context(tick.ppu);
		roundtrip.saved_battle_counters = engine.tick_at(index).battle_counters;
		if (!roundtrip.locks_free || !s1_ok || roundtrip.clock_error)
		{
			// Fail closed before any write: continue live without restore.
			roundtrip.phase = 3;
			write_roundtrip_record(engine.checkpoint.capture_directory, fmt::format("{\"schema\":1,\"source\":\"tick_roundtrip_stage_b\",\"restored\":false,\"reason\":\"%s\"}\n",
																			!s1_ok ? "s1_read_failed" : roundtrip.clock_error ? "clock_journal_overflow" :
																																"locks_busy_before_restore"));
		}
		else if (!engine.checkpoint.memory.write_pages_voice_guarded(tick.ppu, engine.checkpoint.checkpoint_pages, roundtrip.pages_n, roundtrip.restored_bytes))
		{
			roundtrip.phase = 3;
			write_roundtrip_record(engine.checkpoint.capture_directory, "{\"schema\":1,\"source\":\"tick_roundtrip_stage_b\",\"restored\":\"partial\",\"reason\":\"restore_write_failed\"}\n");
			tick.fail("roundtrip_restore_write_failed");
			return true;
		}
		else
		{
			// Read back what was restored before releasing anything to execution.
			std::vector<u8> readback;
			roundtrip.readback_ok = read_pages(engine.checkpoint.checkpoint_pages, readback);
			if (roundtrip.readback_ok)
				static_cast<void>(engine.checkpoint.memory.byte_differences(engine.checkpoint.checkpoint_pages, roundtrip.pages_n, readback, roundtrip.readback_diff, roundtrip.readback_diff_excluded));
			resume_repeat(tick);
			roundtrip.phase = 2;
			roundtrip.pass = roundtrip.branch ? 1 : 0;
		}
		roundtrip.restore_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - restore_begin).count();
	}
	return false;
}

bool pbd::session_runtime::diagnostic_hooks::finish_hold_check(tick_dispatch& tick)
{
	auto& engine = tick.engine;
	auto& roundtrip = tick.engine.diagnostic.roundtrip;
	const u32 index = tick.index;
	if (!roundtrip.active || index != engine.checkpoint.tick_hold_index + 1 || roundtrip.phase != 2 || engine.reexecution.active || !roundtrip.repeat_completed)
		return false;
	if (roundtrip.branch && roundtrip.pass == 1)
	{
		// The branch re-execution (different input) reached N+1. Record it, restore to N again and re-execute tick N
		// with the input script's input. Any rejection fails closed.
		const bool wrong_ok = read_pages(engine.checkpoint.checkpoint_pages, roundtrip.pages_wrong);
		roundtrip.context_wrong = read_context(tick.ppu);
		roundtrip.battle_counters_mismatch = engine.tick_at(index).battle_counters;
		roundtrip.wrong_repeat_completed = roundtrip.repeat_completed;
		roundtrip.wrong_injected = {u32{roundtrip.repeat_row.ports[0].injected_r3}, u32{roundtrip.repeat_row.ports[1].injected_r3}};
		u64 second_written = 0;
		if (!wrong_ok || !guest_locks_free() || roundtrip.clock_error || roundtrip.clock_replay != roundtrip.clock.size() ||
			!engine.checkpoint.memory.write_pages_voice_guarded(tick.ppu, engine.checkpoint.checkpoint_pages, roundtrip.pages_n, second_written))
		{
			roundtrip.phase = 3;
			tick.fail("branch_second_restore_rejected");
			return true;
		}
		resume_repeat(tick);
		roundtrip.repeat_completed = false;
		roundtrip.pass = 2;
		return true;
	}
	// Second arrival at boundary N+1 after re-executing tick N with the same input: compare S2 with S1.
	roundtrip.phase = 3;
	const bool s2_ok = read_pages(engine.checkpoint.checkpoint_pages, roundtrip.pages_s2);
	const auto context_s2 = read_context(tick.ppu);
	const auto& current_battle_counters = engine.tick_at(index).battle_counters;
	u64 s1_s2 = 0, s1_s2_excluded = 0, n_s1 = 0, n_s1_excluded = 0;
	const auto spans = s2_ok ? engine.checkpoint.memory.byte_differences(engine.checkpoint.checkpoint_pages, roundtrip.pages_s1, roundtrip.pages_s2, s1_s2, s1_s2_excluded) : std::string();
	static_cast<void>(engine.checkpoint.memory.byte_differences(engine.checkpoint.checkpoint_pages, roundtrip.pages_n, roundtrip.pages_s1, n_s1, n_s1_excluded));
	const auto context_diff = context_differences(roundtrip.context_s1, context_s2);
	const auto& w1 = roundtrip.saved_battle_counters;
	const auto& wb = roundtrip.battle_counters_mismatch;
	u64 s1_branch = 0, s1_branch_excluded = 0;
	u32 player_branch = 0;
	std::string branch_spans, branch_context;
	if (roundtrip.branch && roundtrip.pass == 2)
	{
		branch_spans = engine.checkpoint.memory.byte_differences(engine.checkpoint.checkpoint_pages, roundtrip.pages_s1, roundtrip.pages_wrong, s1_branch, s1_branch_excluded);
		branch_context = context_differences(roundtrip.context_s1, roundtrip.context_wrong);
		for (usz i = 0; i < engine.checkpoint.checkpoint_pages.size(); i++)
			for (u32 o = 0; o < 4096; o++)
			{
				const u32 address = engine.checkpoint.checkpoint_pages[i] + o;
				if (address >= game_address::actor(0) && address < game_address::actor(2) && roundtrip.pages_s1[i * 4096 + o] != roundtrip.pages_wrong[i * 4096 + o])
					player_branch++;
			}
	}
	write_roundtrip_record(engine.checkpoint.capture_directory, fmt::format(
																	"{\"schema\":1,\"source\":\"tick_roundtrip_stage_b\",\"restored\":true,\"hold_index\":%u,"
																	"\"identity_restore_ok\":%s,\"identity_written_bytes\":%u,\"identity_readback_differing_bytes\":%u,\"identity_readback_differing_excluded_bytes\":%u,\"identity_context_equal\":%s,"
																	"\"restore_readback_ok\":%s,\"restore_readback_differing_bytes\":%u,\"restore_readback_differing_excluded_bytes\":%u,"
																	"\"restored_bytes\":%u,\"restore_ns\":%u,"
																	"\"locks_free_before_restore\":%s,\"clock_recorded\":%u,\"clock_replayed\":%u,\"clock_error\":%s,"
																	"\"repeat_completed\":%s,\"repeat_input_equal\":%s,\"s2_read\":%s,\"tick_changed_bytes_n_to_s1\":%u,\"tick_changed_excluded_bytes\":%u,"
																	"\"s1_s2_differing_bytes\":%u,\"s1_s2_differing_excluded_bytes\":%u,\"s1_s2_spans\":[%s],\"context_s1_s2_differences\":[%s],"
																	"\"branch\":%s,\"branch_raw\":%u,\"branch_repeat_completed\":%s,\"branch_injected\":[%u,%u],\"s1_branch_differing_bytes\":%u,"
																	"\"s1_branch_player_bytes\":%u,\"s1_branch_spans\":[%s],\"branch_context_differences\":[%s],\"witness_branch\":[%u,%u,%u,%u,%u],"
																	"\"witness_s1\":[%u,%u,%u,%u,%u],\"witness_s2\":[%u,%u,%u,%u,%u]}\n",
																	engine.checkpoint.tick_hold_index, json_bool(roundtrip.identity_ok), roundtrip.identity_written, roundtrip.identity_diff, roundtrip.identity_diff_excluded,
																	json_bool(roundtrip.identity_context_equal), json_bool(roundtrip.readback_ok), roundtrip.readback_diff, roundtrip.readback_diff_excluded,
																	roundtrip.restored_bytes, roundtrip.restore_ns, json_bool(roundtrip.locks_free), roundtrip.clock.size(), roundtrip.clock_replay,
																	json_bool(roundtrip.clock_error), json_bool(roundtrip.repeat_completed), json_bool(roundtrip.repeat_equal), json_bool(s2_ok), n_s1, n_s1_excluded,
																	s1_s2, s1_s2_excluded, spans, context_diff,
																	json_bool(roundtrip.branch), roundtrip.branch_raw, json_bool(roundtrip.wrong_repeat_completed), roundtrip.wrong_injected[0], roundtrip.wrong_injected[1],
																	s1_branch, player_branch, branch_spans, branch_context, wb[0], wb[1], wb[2], wb[3], wb[4], w1[0], w1[1], w1[2], w1[3], w1[4],
																	current_battle_counters[0], current_battle_counters[1], current_battle_counters[2], current_battle_counters[3], current_battle_counters[4]));
	return false;
}

void pbd::session_runtime::diagnostic_hooks::compare_repeat(rollback_engine& engine, const update_sample& row)
{
	// The repeat of tick N: compared with its first execution, never published.
	auto& roundtrip = engine.diagnostic.roundtrip;
	const auto& first = engine.sample_at(engine.reexecution.index);
	roundtrip.repeat_completed = row.completed;
	roundtrip.repeat_equal = row.completed && first.after_counter == row.after_counter;
	for (u32 port = 0; port < 2; port++)
	{
		const auto& a = first.ports[port];
		const auto& b = row.ports[port];
		roundtrip.repeat_equal = roundtrip.repeat_equal && a.injected_r3 == b.injected_r3 && a.raw == b.raw && a.effective == b.effective &&
		                         a.held == b.held && a.rising == b.rising && a.stored_held == b.stored_held && a.stored_rising == b.stored_rising;
	}
	g_pbd_replay_timing.store(false, std::memory_order_relaxed);
}

u64 pbd::session_runtime::diagnostic_hooks::repeat_timebase(rollback_engine& engine, u32 pc, u64 live)
{
	// The repeated tick reads the timebase values its first run journaled.
	auto& roundtrip = engine.diagnostic.roundtrip;
	if (roundtrip.phase == 1)
	{
		if (roundtrip.clock.size() < roundtrip.clock.capacity())
			roundtrip.clock.emplace_back(pc, live);
		else
			roundtrip.clock_error = true;
	}
	else if (roundtrip.phase == 2)
	{
		if (roundtrip.clock_replay < roundtrip.clock.size() && roundtrip.clock[roundtrip.clock_replay].first == pc)
			return roundtrip.clock[roundtrip.clock_replay++].second;
		roundtrip.clock_error = true;
	}
	return live;
}

void pbd::session_runtime::diagnostic_hooks::choose_branch(boundary& call, update_sample& row)
{
	// Branch pass: the re-executed tick N consumes a deliberately different port 0 input.
	const auto& roundtrip = call.engine.diagnostic.roundtrip;
	if (call.engine.reexecution.active && roundtrip.branch && roundtrip.pass == 1)
		row.raw[0] = roundtrip.branch_raw;
}

void pbd::session_runtime::diagnostic_hooks::choose_prediction(boundary& call, u32 index, update_sample& row)
{
	auto& engine = call.engine;
	auto& match = call.match;
	auto& playback = call.playback;
	const auto& d = engine.diagnostic;
	// The first pass of a forced correction's window uses the predicted port 0 input.
	if (!engine.reexecution.active && engine.correction.active && engine.correction.phase == 0 && index + engine.correction.depth >= engine.correction.at && index < engine.correction.at)
		row.raw[0] = d.predict_raw;
	// Rolling: a tick not yet known at execution time "now" (the live boundary, or T during a correction) runs with the last
	// confirmed input at now - delay; known ticks run with the authoritative recorded input.
	if (d.roll_delay && index >= d.roll_begin && index < d.roll_end && !call.phase_lockstep(index))
	{
		const u32 now = engine.reexecution.active ? engine.correction.at : index;
		if (index + d.roll_delay > now && !call.all_known_at(now))
		{
			pbd::update_inputs confirmed = engine.input_at(now - d.roll_delay);
			if (playback.replay.session_replay && !match.peer.enabled && now - d.roll_delay < playback.replay.values.size())
				confirmed = {static_cast<u16>(playback.replay.values[now - d.roll_delay]), static_cast<u16>(playback.replay.values[now - d.roll_delay] >> 16)};
			row.raw = {confirmed.p1, confirmed.p2};
		}
	}
}

bool pbd::session_runtime::diagnostic_hooks::ledger_trigger(tick_dispatch& tick)
{
	auto& engine = tick.engine;
	auto& match = tick.match;
	auto& playback = tick.playback;
	const auto& d = tick.engine.diagnostic;
	const u32 index = tick.index;
	if (!d.roll_delay || engine.reexecution.active || engine.correction.clock.replaying || index < d.roll_begin + d.roll_delay)
		return false;
	// The authoritative input of tick T - delay is learned at this boundary; at a lockstep-entry boundary every tick below
	// it is known. Scan the unpublished known ticks for the earliest mismatch.
	const u32 first = std::max(index - d.roll_delay, engine.published.load());
	const u32 known_end = tick.phase_lockstep(index) ? index : index - d.roll_delay + 1;
	u32 m = known_end;
	for (u32 t = first; t < known_end; t++)
	{
		const auto& executed = engine.sample_at(t).raw;
		pbd::update_inputs truth = engine.input_at(t);
		if (playback.replay.session_replay && !match.peer.enabled && t < playback.replay.values.size())
			truth = {static_cast<u16>(playback.replay.values[t]), static_cast<u16>(playback.replay.values[t] >> 16)};
		if (t < d.roll_end && (executed[0] != truth.p1 || executed[1] != truth.p2))
		{
			m = t;
			break;
		}
	}
	const bool roll = m < known_end;
	// Ticks before m (all known ticks when they matched) can never be re-executed again.
	tick.publish_through(roll ? m : known_end);
	if (roll)
	{
		engine.correction.at = index;
		engine.correction.depth = index - m;
		engine.correction.all_known = tick.phase_lockstep(index);
		engine.correction.phase = 0;
		engine.correction.clock.mismatches = 0;
		match.peer.corrections++;
	}
	return roll;
}

void pbd::session_runtime::diagnostic_hooks::scripted_playback_action(replay_steps& steps, const replay_test_action& a, bool& handled)
{
	auto& playback = steps.playback;
	handled = true;
	if (a.kind == 'p')
	{
		steps.set_pause(true);
		playback.replay.test.resume_at = session_clock::now() + std::chrono::milliseconds(std::max(a.value, 0));
	}
	else if (a.kind == 's')
	{
		steps.set_pause(true);
		playback.replay.test.steps = static_cast<u32>(std::max(a.value, 0));
		playback.replay.test.step_resume = true;
	}
	else if (a.kind == 'v')
		steps.set_speed(a.value);
	else if (a.kind == 'w')
	{
		playback.replay.test.pad_word = static_cast<u16>(a.value);
		steps.read_pad();
	}
	else if (a.kind == 't')
	{
		steps.take(static_cast<u32>(a.value));
		playback.replay.test.word = a.word;
		playback.replay.test.word_set = a.value != 0;
	}
	else
		handled = false;
}

void pbd::session_runtime::diagnostic_hooks::scripted_action(replay_steps& steps, const replay_test_action& a)
{
	auto& playback = steps.playback;
	bool handled = false;
	scripted_playback_action(steps, a, handled);
	if (handled)
		return;
	const auto take_side = [&](u32 side)
	{
		if (steps.fighting_now)
			steps.start_takeover(side);
		else
			steps.arm_takeover(side);
	};
	if (a.kind == 'k')
	{
		playback.takeover.null_input = false;
		playback.replay.test.word = a.word;
		playback.replay.test.word_set = true;
		take_side(static_cast<u32>(a.value));
	}
	else if (a.kind == 'u')
	{
		playback.takeover.null_input = true;
		playback.replay.test.word_set = false;
		take_side(static_cast<u32>(a.value));
	}
	else if (a.kind == 'l' || a.kind == 'h')
	{
		playback.takeover.null_input = false;
		take_side(a.kind == 'l' ? 1 : 2);
	}
	else if (a.kind == 'e' && playback.takeover.phase == pbd::replay_takeover::phase::controlling)
		steps.show_prompt();
	else if (a.kind == 'g' && playback.takeover.phase >= pbd::replay_takeover::phase::controlling)
		steps.try_again();
	else if (a.kind == 'r' && playback.takeover.phase == pbd::replay_takeover::phase::end_prompt)
		steps.return_to_replay();
	else if (a.kind == 'r' || a.kind == 'g')
		playback.replay.test.choice_pending = a.kind == 'g' ? 1 : 2;
	else if (a.kind == 'b')
		steps.previous_round();
	else if (a.kind == 'n')
		steps.next_round();
	else if (a.kind == 'x')
		steps.seek_by(a.value);
	else if (a.kind == 'y')
		steps.seek_to(static_cast<u32>(std::max(a.value, 0)));
	else if (a.kind == 'o')
		steps.go_to_round(static_cast<u32>(std::max(a.value, 0)));
	else if (a.kind == 'c')
		steps.take_over(static_cast<u32>(a.value));
}

bool pbd::session_runtime::diagnostic_hooks::scripted_replay_actions(replay_steps& steps)
{
	// Control actions scripted by boundary stand in for a controller in unattended checks.
	auto& test = steps.playback.replay.test;
	while (test.next < test.actions.size() && test.actions[test.next].boundary <= steps.index)
	{
		const auto& a = test.actions[test.next++];
		scripted_action(steps, a);
		if (steps.engine.session.pending_end == guard_failed)
			return false;
		if (steps.playback.takeover.redispatch)
			return true;
	}
	return false;
}

void pbd::session_runtime::diagnostic_hooks::append_poll_ages(std::string& text, u32 port)
{
	// How old the sampled word is: since the game's newest cellPadGetData of the port, and since the host pad handlers'
	// newest completed poll. Microseconds, -1 = never seen.
	const s64 now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now().time_since_epoch()).count();
	const s64 got_ns = g_pbd_pad_getdata_ns[port & 1].load(std::memory_order_relaxed);
	const s64 poll_ns = g_pbd_pad_poll_ns.load(std::memory_order_relaxed);
	fmt::append(text, ",\"getdata_age_us\":%d,\"poll_age_us\":%d", got_ns ? static_cast<s32>((now_ns - got_ns) / 1000) : -1,
		poll_ns ? static_cast<s32>((now_ns - poll_ns) / 1000) : -1);
}

u32 pbd::session_runtime::diagnostic_hooks::ledger_delay(const rollback_engine& engine)
{
	return engine.diagnostic.roll_delay;
}

bool pbd::session_runtime::diagnostic_hooks::ledger_provisional(const rollback_engine& engine, u32 index)
{
	// Rolling rows in [begin, end + delay - 1) may still be re-executed by a later correction.
	const auto& d = engine.diagnostic;
	return d.roll_delay && index >= d.roll_begin && index + 1 < d.roll_end + d.roll_delay;
}

bool pbd::session_runtime::diagnostic_hooks::past_peer_window(const rollback_engine& engine, const peer_match& match, u32 index)
{
	return engine.diagnostic.peer_window_end && index >= engine.diagnostic.peer_window_end + match.peer.delay;
}

u32 pbd::session_runtime::diagnostic_hooks::peer_window_end(const rollback_engine& engine)
{
	return engine.diagnostic.peer_window_end;
}

u16 pbd::session_runtime::diagnostic_hooks::predicted_word(const rollback_engine& engine)
{
	return engine.diagnostic.predict_raw;
}

void pbd::session_runtime::diagnostic_hooks::replay_timing(rollback_engine& engine, bool active)
{
	if (active && syscall_timing())
	{
		engine.diagnostic.syscall_ns.fill(0);
		engine.diagnostic.syscall_count.fill(0);
	}
	g_pbd_replay_timing.store(active, std::memory_order_relaxed);
}

void pbd::session_runtime::diagnostic_hooks::append_syscall_times(rollback_engine& engine, std::string& text)
{
	if (!syscall_timing())
		return;
	// Syscall wall time inside this replayed tick (owner thread), total and the top six by time, kept in descending
	// (time, code) order as each code is seen.
	auto& d = engine.diagnostic;
	u64 total = 0, count = 0;
	std::array<std::pair<u64, u32>, 6> by_time{};
	usz top = 0;
	for (u32 code = 0; code < d.syscall_ns.size(); code++)
	{
		if (!d.syscall_count[code])
			continue;
		total += d.syscall_ns[code];
		count += d.syscall_count[code];
		const std::pair<u64, u32> entry{d.syscall_ns[code], code};
		usz at = top;
		for (; at && by_time[at - 1] < entry; at--)
			if (at < by_time.size())
				by_time[at] = by_time[at - 1];
		if (at < by_time.size())
		{
			by_time[at] = entry;
			top = std::min(top + 1, by_time.size());
		}
	}
	fmt::append(text, "\"syscall_total_ns\":%u,\"syscall_count\":%u,\"syscalls\":[", total, count);
	for (usz i = 0; i < top; i++)
	{
		const auto [ns, code] = by_time[i];
		if (const std::string_view name = ppu_syscall_name_view(code); !name.empty())
			fmt::append(text, "%s[\"%s\",%u,%u]", i ? "," : "", name, d.syscall_count[code], ns);
		else
			fmt::append(text, "%s[\"syscall_%u\",%u,%u]", i ? "," : "", code, d.syscall_count[code], ns);
	}
	text += "],";
	d.syscall_ns.fill(0);
	d.syscall_count.fill(0);
}

bool pbd::session_runtime::diagnostic_hooks::syscall_timing() noexcept
{
	// Read once: only a run that reads the syscall times of corrected rows asks for them.
	static const bool requested = []
	{
		return switch_is(pbd::env::find("PBD_REPLAY_SYSCALL_TIMING"), "1");
	}();
	return requested;
}

void pbd::session_runtime::diagnostic_hooks::syscall_time(u64 code, u64 ns) noexcept
{
	if (code >= 1024 || !g_fxo->is_init<pbd::rollback_session>())
		return;
	auto& session = g_fxo->get<pbd::rollback_session>();
	if (!session.m_engine)
		return;
	session.m_engine->diagnostic.syscall_ns[code] += ns;
	session.m_engine->diagnostic.syscall_count[code]++;
}

bool pbd::session_runtime::diagnostic_hooks::dummy_test_complete(const practice_state& practice)
{
	return practice.dummy.test.complete;
}
