// The rollback session's diagnostic extension. Only diagnostic builds compile this file.
#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#if defined(PBD_DIAGNOSTIC_BUILD) && defined(PBD_TEST_STYLE_DELAY)
#include "Emu/PBD/emulator/game/pbd_function_hook_game.h"
#include "Emu/PBD/core/session/pbd_exit_gate_rule.h"
#endif
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/core/session/pbd_diagnostic_harness.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/PBD/emulator/session/pbd_ordinary_metrics.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"
#include "Emu/PBD/emulator/session/pbd_json_words.h"
#include "Emu/Cell/lv2/sys_mutex.h"
#include "Emu/IdManager.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"

#include <shared_mutex>

using namespace pbd::session_runtime;

namespace
{
	// The boundary a switch names, inside the input script. An index the script does not reach fails the session with `message`.
	std::optional<u32> named_boundary(const rollback_engine& engine, const char* name, const char* message)
	{
		const auto text = engine.configuration.find_native(name);
		if (!text || !*text)
			return std::nullopt;
		u32 value = 0;
		require(pbd::env::parse_u32_decimal(text, value) && value < engine.rows.inputs.size(), message);
		return value;
	}

	void configure_hold(rollback_engine& engine)
	{
		auto& d = engine.diagnostic;
		d.hold_index = named_boundary(engine, "PBD_TICK_HOLD_INDEX", "tick_hold_index_invalid");
		require(!d.hold_index || *d.hold_index + 1 < engine.rows.inputs.size(), "tick_hold_index_invalid");
		if (const auto ms = engine.configuration.find_native("PBD_TICK_HOLD_MS"); ms && *ms)
			require(pbd::env::parse_u32_decimal(ms, d.hold_ms) && d.hold_ms >= 1 && d.hold_ms <= 1000, "tick_hold_ms_invalid");
	}

	// The first boundary after the two that hold the main thread; the other experiments begin there.
	u32 after_hold(const diagnostic_state& d) noexcept
	{
		return d.hold_index.value_or(0) + 2;
	}
} // namespace

void pbd::session_runtime::diagnostic_hooks::configure_input_options(rollback_engine& engine)
{
#ifdef _WIN32
	engine.diagnostic.saved_fighter_index = named_boundary(engine, "PBD_SAVED_FIGHTER_PROBE_INDEX", "saved_fighter_probe_index_invalid");
#else
	engine.diagnostic.saved_fighter_index.reset();
	if (const auto* value = engine.configuration.find_native("PBD_SAVED_FIGHTER_PROBE_INDEX"); value && *value)
		pbd_session_log.warning("Saved fighter checkpoint unavailable on this platform. Continuing without the probe.");
#endif
}

void pbd::session_runtime::diagnostic_hooks::configure_checkpoints(rollback_engine& engine)
{
	configure_hold(engine);
	engine.diagnostic.restore_suspend = switch_is(engine.configuration.find_native("PBD_RESTORE_SUSPEND"), "1");
	if (const auto effect = engine.configuration.find_native("PBD_TICK_EFFECT_HASH"); effect && *effect)
		engine.diagnostic.effect_hash = !switch_is(effect, "0");
	if (switch_is(pbd::diagnostic_harness::find_native(engine.configuration, "PBD_TICK_ROUNDTRIP"), "1"))
	{
		require(!engine.checkpoint.pages.empty() && engine.diagnostic.hold_index && pbd::session_mode::measured(), "tick_roundtrip_requires_probe");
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
		require(!engine.checkpoint.pages.empty(), "tick_dump_requires_probe");
		auto& indices = engine.diagnostic.dump_indices;
		for (pbd::env::native_string_view rest(dumps);;)
		{
			const auto comma = rest.find(L',');
			u32 value = 0;
			require(indices.size() < 8 && pbd::env::parse_u32_decimal(rest.substr(0, comma), value) && value > 0 &&
						value < engine.rows.inputs.size() && std::find(indices.begin(), indices.end(), value) == indices.end(),
				"tick_dump_index_invalid");
			indices.push_back(value);
			if (comma == pbd::env::native_string_view::npos)
				break;
			rest.remove_prefix(comma + 1);
		}
	}
	if (const auto late = engine.configuration.find_native("PBD_TICK_LATE_INDEX"); late && *late)
	{
		require(!engine.checkpoint.pages.empty(), "tick_late_probe_requires_probe");
		u32 value = 0;
		require(pbd::env::parse_u32_decimal(late, value) && value >= after_hold(engine.diagnostic) && value < engine.rows.inputs.size(),
			"tick_late_index_invalid");
		engine.diagnostic.late_index = value;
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
		require(pbd::guest_memory::access(pbd::supported_game::frame_counter, &word, sizeof(word), true), "sync_frame_counter_write_failed");
		pbd_session_log.warning("session sync: frame counter 0x%x %u -> %u at the first boundary", pbd::supported_game::frame_counter, before, value);
	}
}

namespace
{
	// The decimal switch `name`, at most `max`. An unset or empty switch fails the session with `missing`; text that is not
	// such a number fails it with `invalid`.
	u32 required_u32(const pbd::configuration::environment& input, const char* name, u32 max, const char* missing, const char* invalid)
	{
		const auto text = pbd::diagnostic_harness::find_native(input, name);
		pbd::session_runtime::require(text && *text, missing);
		u32 value = 0;
		pbd::session_runtime::require(pbd::env::parse_u32_decimal(text, value) && value <= max, invalid);
		return value;
	}
} // namespace

void pbd::session_runtime::diagnostic_hooks::configure_ledger(rollback_engine& engine)
{
	if (const auto delay = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_TICK_ROLL_DELAY"); delay && *delay)
	{
		auto& d = engine.diagnostic;
		d.roll_delay = required_u32(engine.configuration, "PBD_TICK_ROLL_DELAY", 0xffff, "tick_rolling_parameter_missing", "tick_rolling_parameter_invalid");
		d.roll_begin = required_u32(engine.configuration, "PBD_TICK_ROLL_BEGIN", 0xffff, "tick_rolling_parameter_missing", "tick_rolling_parameter_invalid");
		d.roll_end = required_u32(engine.configuration, "PBD_TICK_ROLL_END", 0xffff, "tick_rolling_parameter_missing", "tick_rolling_parameter_invalid");
		require(!engine.checkpoint.ring.empty() && !d.roundtrip.active && !d.late_index, "tick_rolling_requires_ring_without_roundtrip_or_late_probe");
		require(d.roll_delay >= 1 && d.roll_delay <= 8 && d.roll_delay < engine.checkpoint.ring.size() && d.roll_begin >= after_hold(d) + d.roll_delay &&
					d.roll_begin + d.roll_delay <= d.roll_end && d.roll_end + d.roll_delay <= engine.rows.extent(),
			"tick_rolling_window_invalid");
		require(engine.correction.open_journal(engine.checkpoint.capture_directory), "cannot_create_tick_correction_exclusively");
		engine.correction.enabled = true;
	}
}

bool pbd::session_runtime::diagnostic_hooks::configure_legacy_peer_window(rollback_engine& engine, peer_state& peer)
{
	// The window a peer session used before the direct policy: corrections from PBD_TICK_ROLL_BEGIN, lockstep again from
	// PBD_TICK_ROLL_END (zero keeps the window open).
	peer.window_begin = required_u32(engine.configuration, "PBD_TICK_ROLL_BEGIN", 0x7fff0000u, "peer_parameter_missing", "peer_parameter_invalid");
	const u32 end = required_u32(engine.configuration, "PBD_TICK_ROLL_END", 0x7fff0000u, "peer_parameter_missing", "peer_parameter_invalid");
	require(peer.window_begin >= after_hold(engine.diagnostic) + peer.prediction.arrival_delay, "peer_parameters_invalid");
	require(!end || (peer.window_begin + peer.prediction.arrival_delay <= end && end + peer.prediction.arrival_delay < engine.rows.extent()),
		"peer_parameters_invalid");
	engine.diagnostic.peer_window_end = end;
	return true;
}

void pbd::session_runtime::diagnostic_hooks::configure_correct_at(rollback_engine& engine, bool peer_enabled)
{
	if (const auto at = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_TICK_CORRECT_AT"); at && *at)
	{
		const auto& d = engine.diagnostic;
		require(!engine.checkpoint.ring.empty() && !d.roundtrip.active && !d.roll_delay && !peer_enabled, "tick_correction_requires_ring_without_roundtrip");
		const u32 correct_at = required_u32(engine.configuration, "PBD_TICK_CORRECT_AT", 0xffff, "tick_correct_at_invalid", "tick_correct_at_invalid");
		const u32 depth = required_u32(engine.configuration, "PBD_TICK_CORRECT_DEPTH", 8, "tick_correct_depth_invalid", "tick_correct_depth_invalid");
		engine.diagnostic.predict_raw =
			static_cast<u16>(required_u32(engine.configuration, "PBD_TICK_PREDICT_RAW", 0xffff, "tick_predict_raw_invalid", "tick_predict_raw_invalid"));
		require(depth >= 1 && depth < engine.checkpoint.ring.size() && correct_at >= after_hold(d) + depth && correct_at < engine.rows.inputs.size() &&
					(!d.late_index || d.late_index > correct_at),
			"tick_correction_window_invalid");
		engine.correction.window.aim(correct_at, depth, false);
		require(engine.correction.open_journal(engine.checkpoint.capture_directory), "cannot_create_tick_correction_exclusively");
		engine.correction.enabled = true;
	}
}

void pbd::session_runtime::diagnostic_hooks::validate(const rollback_engine& engine, bool capture)
{
	// Round trips restore at input dispatch, where compiled code discards cached registers; rolling uses the correction's
	// restore. Under LLVM both need write capture.
	require(capture || !engine.diagnostic.roundtrip.active, "compiled_roundtrip_requires_capture");
	require(capture || !engine.diagnostic.roll_delay, "compiled_rolling_requires_capture");
	// A tick that runs again takes its time from its number. Without the battle clock it would read the host's.
	require(engine.battle_clock.enabled() || !engine.correction.enabled, "correction_requires_battle_clock");
}

const char* pbd::session_runtime::diagnostic_hooks::open_spectator_trace(spectator_state& spectator)
{
	if (const auto* trace = pbd::configuration::current().find_native("PBD_SPECTATOR_EXECUTED_TRACE"); trace && *trace)
	{
		const auto incomplete = []() noexcept
		{
			pbd_session_log.warning("Spectator execution trace incomplete. Watching continues.");
		};
		bool invalid = false;
		if (!pbd::try_optional([&]
				{
					const std::filesystem::path path(trace);
					if ((invalid = !path.is_absolute()))
						return;
					auto& file = spectator.execution_file.emplace();
					if (!file.open(pbd::env::to_utf8(path)) || !file.start(pbd::diagnostics::cancel_write, {}, incomplete))
					{
						spectator.execution_file.reset();
						incomplete();
					}
				}))
		{
			spectator.execution_file.reset();
			incomplete();
		}
		if (invalid)
			return "spectator_executed_trace_invalid";
	}
	return nullptr;
}

bool pbd::session_runtime::diagnostic_hooks::experiment_active(const rollback_engine& engine)
{
	return engine.diagnostic.roundtrip.active || engine.diagnostic.roll_delay || engine.diagnostic.late_index;
}

bool pbd::session_runtime::diagnostic_hooks::saved_fighter_probe(boundary& call)
{
	auto& engine = call.engine;
	auto& match = call.match;
	if (!engine.diagnostic.saved_fighter_index || !call.fresh_boundary() ||
		engine.next_index != *engine.diagnostic.saved_fighter_index)
		return false;
	// Checks a genuinely played saved-fighter entry. It never edits RAM or the save, and never marks its checkpoint as the
	// launcher's start state.
	pbd::replay_carry::vs_match_history history;
	u32 mode = 0;
	bool valid = engine.session.enabled && match.peer.enabled && !match.lobby.set && !pbd::character_rule::banned(engine.generation) &&
	             engine.session.matches > 0 && read_word(pbd::supported_game::game_mode_address, mode) && mode == pbd::supported_game::versus_mode;
	u32 scene = 0, subscene = 0;
	valid = valid && read_word(pbd::supported_game::scene_address, scene) && scene == pbd::supported_game::scene::character_select &&
	        read_word(pbd::supported_game::subscene_address, subscene) && subscene == pbd::supported_game::scene::nothing_pending &&
	        pbd::replay_carry::read_vs_match_history(call.ppu, engine.generation, history) && history.completed_games > 0;
	for (u32 side = 0; side < 2; ++side)
	{
		u32 row = 0, cursor = 0, state = 0, last = 0;
		valid = valid && read_word(game_address::selected_rows[0] + side * 4, row) && row >= pbd::character_rule::first_jinpachi_row && row <= 83 &&
		        read_word(game_address::select_record(side), cursor) && cursor == pbd::character_rule::jinpachi_cursor &&
		        read_word(game_address::select_record(0) + game_address::select_state + side * game_address::select_player_stride, state) &&
		        (state >> 24) == 3 && read_word(game_address::save_last_characters[0] + side * 4, last);
		pbd_session_log.notice("Played saved-fighter probe: side=%u previousRow=%u cursor=%u state=%u savedLast=%u completedGames=%u verified=%u",
			side, row, cursor, state >> 24, last, history.completed_games, valid ? 1u : 0u);
	}
	if (!valid)
	{
		call.end_at_guard("saved_fighter_probe_failed", guard_record::detail);
		engine.release_callback();
		return true;
	}
	call.finish(user_stopped);
	Emu.CallFromMainThread([]
		{
			Emu.PBDInspectCheckpoint();
		});
	engine.release_callback();
	return true;
}

update_sample* pbd::session_runtime::diagnostic_hooks::repeat_sample(rollback_engine& engine)
{
	return engine.reexecution.active() && !engine.correction.enabled ? &engine.diagnostic.roundtrip.repeat_row : nullptr;
}

bool pbd::session_runtime::diagnostic_hooks::repeat_entry(tick_dispatch& tick)
{
	// The repeated tick ends at the input stages; reaching the next entry means the repeat ran away.
	if (tick.engine.reexecution.active() && !tick.engine.correction.enabled && !tick.playback.takeover.bridge.active)
	{
		tick.fail("roundtrip_repeat_entry");
		return true;
	}
	return false;
}

void pbd::session_runtime::diagnostic_hooks::tick_probe(tick_dispatch& tick, const char* phase)
{
	auto& engine = tick.engine;
	if (engine.checkpoint.pages.empty())
		return;
	const u32 index = tick.index;
	auto& ppu = tick.ppu;
	try
	{
		const auto begun = session_clock::now();
		std::vector<u8> bytes(engine.checkpoint.pages.bytes());
		u32 unreadable = 0;
		for (usz i = 0; i < engine.checkpoint.pages.addresses().size(); i++)
			unreadable += !pbd::guest_memory::access(engine.checkpoint.pages.addresses()[i], bytes.data() + i * 4096, 4096, false);
		std::string lwmutexes;
		for (u32 address : game_address::lwmutexes)
		{
			std::array<be_t<u32>, 5> w{};
			const bool read = pbd::guest_memory::access(address, w.data(), sizeof(w), false);
			if (!lwmutexes.empty())
				lwmutexes += ',';
			lwmutexes += fmt::format("[%u,%s,%u,%u,%u,%u,%u]", address, json_bool(read), u32{w[0]}, u32{w[1]}, u32{w[2]}, u32{w[3]}, u32{w[4]});
		}
		bool mutex_read = false, mutex_waiters = false;
		u32 mutex_owner = 0, mutex_locks = 0;
		if (auto* mutex = idm::check_unlocked<lv2_obj, lv2_mutex>(draw_signal_mutex_id))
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
		const auto bin_utf8 = pbd::env::to_utf8(std::filesystem::path(stem) += ".bin");
		pbd::diagnostic_output out(bin_utf8, fs::write_new + fs::isfile);
		bool written = !!out;
		const u32 count = static_cast<u32>(engine.checkpoint.pages.addresses().size());
		const u32 cr = ppu.cr.pack();
		const std::array<u8, 4> xer{u8{ppu.xer.so}, u8{ppu.xer.ov}, u8{ppu.xer.ca}, ppu.xer.cnt};
		written = written && out.write("DRTPB001", 8) == 8 && out.write(&index, 4) == 4 && out.write(&count, 4) == 4 &&
		          out.write(engine.checkpoint.pages.addresses().data(), count * 4ull) == count * 4ull &&
		          out.write(bytes.data(), bytes.size()) == bytes.size() && out.write(ppu.gpr, sizeof(ppu.gpr)) == sizeof(ppu.gpr) &&
		          out.write(ppu.fpr, sizeof(ppu.fpr)) == sizeof(ppu.fpr) && out.write(ppu.vr, sizeof(ppu.vr)) == sizeof(ppu.vr) && out.write(&cr, 4) == 4 &&
		          out.write(&ppu.lr, 8) == 8 && out.write(&ppu.ctr, 8) == 8 && out.write(xer.data(), 4) == 4 && out.write(&ppu.cia, 4) == 4;
		const auto mutex_state = pbd::json::object_writer{}
		                             .integer("id", draw_signal_mutex_id)
		                             .boolean("read", mutex_read)
		                             .integer("owner", mutex_owner)
		                             .boolean("waiters", mutex_waiters)
		                             .integer("lock_count", mutex_locks)
		                             .text();
		const auto row = pbd::json::object_writer{}
		                     .string("type", "probe")
		                     .integer("index", index)
		                     .string("phase", phase)
		                     .integer("pages", count)
		                     .integer("unreadable_pages", unreadable)
		                     .integer("capture_ns", capture_ns)
		                     .boolean("written", written)
		                     .value("lwmutex", '[' + lwmutexes + ']')
		                     .value("mutex", mutex_state)
		                     .integer("owner_id", ppu.id)
		                     .integer("cia", ppu.cia)
		                     .line();
		const auto json_utf8 = pbd::env::to_utf8(std::filesystem::path(stem) += ".json");
		pbd::diagnostic_output json(json_utf8, fs::write_new + fs::isfile);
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
		const auto path = pbd::env::to_utf8(directory / "tick-roundtrip.json");
		pbd::diagnostic_output out(path, fs::write_new + fs::isfile);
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
	engine.carried.previous_held = roundtrip.previous_held_n;
	// Discard the undone N+1 entry; the update trace keeps the first row N.
	tick.row = {};
	engine.update_active = false;
	roundtrip.repeat_row = {};
	roundtrip.repeat_row.entry_seen = true;
	roundtrip.repeat_row.entry_r1 = tick.ppu.gpr[1];
	roundtrip.repeat_row.before_read = true;
	roundtrip.repeat_row.before_counter = roundtrip.counter_n;
	engine.reexecution.begin(tick.index - 1);
	g_pbd_replay_frame.store(!match.peer.enabled || engine.correction.frames == replayed_frames::withheld, std::memory_order_relaxed);
	engine.pacing.skip_draws.store(engine.correction.frames != replayed_frames::drawn ? 1u : 0u, std::memory_order_relaxed);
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
	if (roundtrip.active && index == engine.diagnostic.hold_index && roundtrip.phase == 0)
	{
		// The verification snapshot at boundary N: tick write set, owner context and the session's input state.
		roundtrip.snapshot_ok = read_pages(engine.checkpoint.pages.addresses(), roundtrip.pages_n);
		roundtrip.context_n = read_context(tick.ppu);
		roundtrip.previous_held_n = engine.carried.previous_held;
		roundtrip.counter_n = tick.row.before_counter;
		roundtrip.clock.clear();
		if (roundtrip.snapshot_ok)
		{
			// Identity restore: write the snapshot back at the same boundary, then read it back.
			std::vector<u8> readback;
			roundtrip.identity_ok = engine.checkpoint.memory.write_pages_voice_guarded(
										tick.ppu, engine.checkpoint.pages.addresses(), roundtrip.pages_n, roundtrip.identity_written) &&
			                        read_pages(engine.checkpoint.pages.addresses(), readback);
			if (roundtrip.identity_ok)
				static_cast<void>(engine.checkpoint.memory.byte_differences(
					engine.checkpoint.pages.addresses(), roundtrip.pages_n, readback, roundtrip.identity_diff, roundtrip.identity_diff_excluded, false));
			roundtrip.identity_context_equal = context_differences(roundtrip.context_n, read_context(tick.ppu)).empty();
		}
		roundtrip.phase = roundtrip.snapshot_ok ? 1 : 3;
		if (!roundtrip.snapshot_ok)
		{
			const auto record = pbd::json::object_writer{}
			                        .integer("schema", 1)
			                        .string("source", "tick_roundtrip_stage_b")
			                        .boolean("restored", false)
			                        .string("reason", "snapshot_read_failed")
			                        .line();
			write_roundtrip_record(engine.checkpoint.capture_directory, record);
		}
	}
	if (roundtrip.active && index == *engine.diagnostic.hold_index + 1 && roundtrip.phase == 1)
	{
		const auto restore_begin = session_clock::now();
		roundtrip.locks_free = guest_locks_free();
		const bool s1_ok = read_pages(engine.checkpoint.pages.addresses(), roundtrip.pages_s1);
		roundtrip.context_s1 = read_context(tick.ppu);
		roundtrip.saved_battle_counters = engine.rows.tick_at(index).battle_counters;
		if (!roundtrip.locks_free || !s1_ok || roundtrip.clock_error)
		{
			// Fail closed before any write: continue live without restore.
			roundtrip.phase = 3;
			const auto record = pbd::json::object_writer{}
			                        .integer("schema", 1)
			                        .string("source", "tick_roundtrip_stage_b")
			                        .boolean("restored", false)
			                        .string("reason", !s1_ok ? "s1_read_failed" : roundtrip.clock_error ? "clock_journal_overflow" :
																										  "locks_busy_before_restore")
			                        .line();
			write_roundtrip_record(engine.checkpoint.capture_directory, record);
		}
		else if (!engine.checkpoint.memory.write_pages_voice_guarded(
					 tick.ppu, engine.checkpoint.pages.addresses(), roundtrip.pages_n, roundtrip.restored_bytes))
		{
			roundtrip.phase = 3;
			const auto record = pbd::json::object_writer{}
			                        .integer("schema", 1)
			                        .string("source", "tick_roundtrip_stage_b")
			                        .string("restored", "partial")
			                        .string("reason", "restore_write_failed")
			                        .line();
			write_roundtrip_record(engine.checkpoint.capture_directory, record);
			tick.fail("roundtrip_restore_write_failed");
			return true;
		}
		else
		{
			// Read back what was restored before releasing anything to execution.
			std::vector<u8> readback;
			roundtrip.readback_ok = read_pages(engine.checkpoint.pages.addresses(), readback);
			if (roundtrip.readback_ok)
				static_cast<void>(engine.checkpoint.memory.byte_differences(
					engine.checkpoint.pages.addresses(), roundtrip.pages_n, readback, roundtrip.readback_diff, roundtrip.readback_diff_excluded, false));
			resume_repeat(tick);
			roundtrip.phase = 2;
			roundtrip.pass = roundtrip.branch ? 1 : 0;
		}
		roundtrip.restore_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - restore_begin).count();
	}
	return false;
}

#if defined(PBD_DIAGNOSTIC_BUILD) && defined(PBD_TEST_STYLE_DELAY)
// After the mount lock is released, delay completion on background PPUs only. A synchronous read on
// the owner cannot wait for its own next boundary. No read may outlive a missed release indefinitely.
void pbd::fn_hook::delay_style_read(ppu_thread& reader)
{
	auto owner = running.style_read_owner.load();
	if (!owner)
		return;
	pbd_session_log.warning("Style probe read on PPU 0x%x, owner 0x%x", reader.id, owner);
	if (owner == reader.id)
		return;
	const auto start = session_clock::now();
	while (running.style_read_owner.load() == owner && !(reader.state & (cpu_flag::exit + cpu_flag::req_exit)))
	{
		if (session_clock::now() - start >= std::chrono::seconds(3))
		{
			if (running.style_read_owner.compare_exchange_strong(owner, 0))
				pbd_session_log.warning("Style probe disarmed before release on PPU 0x%x", reader.id);
			break;
		}
		pbd::sleep_unlocked(reader, std::chrono::milliseconds(2));
	}
	pbd_session_log.warning("Style probe read released on PPU 0x%x, still armed %u", reader.id, running.style_read_owner.load());
}

static void probe_style_load(tick_dispatch& tick)
{
	namespace phase = pbd::supported_game::battle_phase;
	namespace rule = pbd::exit_gate_rule;
	auto& probe = pbd::fn_hook::running;
	const auto pending = tick.match_view.pending_phase();
	const bool result = pending && *pending >= phase::first_knockout && *pending <= phase::last_result &&
	                    pbd::supported_game::battle_scene(pbd::guest_memory::word(pbd::supported_game::scene_address));
	if (!result)
	{
		probe.style_read_owner.store(0);
		probe.style_result = probe.style_held = false;
		return;
	}
	if (!probe.style_result)
	{
		probe.style_result = true;
		for (u32 side = 0; side < 2; ++side)
			if (pbd::guest_memory::halfword(pbd::game_address::actor(side) + pbd::actor_field::fighter) == pbd::game_address::mokujin)
				probe.style_read_owner.store(tick.ppu.id);
	}
	if (!probe.style_read_owner.load())
		return;
	const bool held = probe.gate_hold.load() != 0;
	if (!std::exchange(probe.style_held, held) || held)
		return;
	const auto look = []
	{
		return rule::look([](u32 address, void* data, u32 size)
			{
				return pbd::guest_memory::access(address, data, size, false);
			});
	};
	const auto before = look();
	probe.style_read_owner.store(0);
	const auto start = session_clock::now();
	auto after = before;
	while (after == rule::screen::loading && session_clock::now() - start < std::chrono::seconds(1) &&
		   !(tick.ppu.state & (cpu_flag::exit + cpu_flag::req_exit)))
	{
		pbd::sleep_unlocked(tick.ppu, std::chrono::milliseconds(2));
		after = look();
	}
	pbd_session_log.warning("Style probe boundary %u, owner 0x%x, loading before %u, loaded while parked %u", tick.index, tick.ppu.id,
		before == rule::screen::loading ? 1u : 0u, before == rule::screen::loading && after == rule::screen::loaded ? 1u : 0u);
}
#endif

bool pbd::session_runtime::diagnostic_hooks::hold_main_thread(tick_dispatch& tick)
{
#if defined(PBD_DIAGNOSTIC_BUILD) && defined(PBD_TEST_STYLE_DELAY)
	if (!tick.match.peer.enabled && (tick.spectator.channel || tick.engine.direct_match.enabled()) && !tick.engine.reexecution.active())
		probe_style_load(tick);
#endif
	auto& engine = tick.engine;
	auto& d = engine.diagnostic;
	if (!d.hold_index || !pbd::session_mode::measured())
		return false;
	const bool held = tick.index == *d.hold_index || tick.index == *d.hold_index + 1;
	if (held && d.roundtrip.phase < 2)
	{
		// The main thread waits here without its share of the memory lock. Pages that change between the two probes were
		// written by another thread.
		{
			const memory_wait away{tick.ppu};
			tick_probe(tick, "before");
			const auto held_from = session_clock::now();
			while (session_clock::now() - held_from < std::chrono::milliseconds(d.hold_ms) &&
				   !(tick.ppu.state & (cpu_flag::exit + cpu_flag::req_exit)))
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			tick_probe(tick, "after");
		}
		if (restore_hold_origin(tick))
			return true;
	}
	return finish_hold_check(tick);
}

void pbd::session_runtime::diagnostic_hooks::hash_effects(rollback_engine& engine, tick_sample& tick, bool online)
{
	tick.effect_read = engine.diagnostic.effect_hash.value_or(!online);
	for (u32 region = 0; tick.effect_read && region < effect_candidate_regions.size(); region++)
	{
		pbd::fnv1a64 hash;
		std::array<u8, 4096> page{};
		const u32 base = effect_candidate_regions[region];
		for (u32 offset = 0; offset < 0x10000; offset += 4096)
		{
			tick.effect_read = pbd::guest_memory::access(base + offset, page.data(), page.size(), false) && tick.effect_read;
			pbd::fnv1a64 page_hash;
			hash.add_bytes(page);
			page_hash.add_bytes(page);
			tick.effect_pages[region * 16 + offset / 4096] = page_hash.value();
		}
		tick.effect[region] = hash.value();
	}
}

void pbd::session_runtime::diagnostic_hooks::write_snapshots(tick_dispatch& tick)
{
	auto& engine = tick.engine;
	const auto& d = engine.diagnostic;
	const auto& session = engine.session;
	const u32 index = tick.index;
	if (!engine.checkpoint.pages.empty() && !engine.reexecution.active())
	{
		const bool named = std::find(d.dump_indices.begin(), d.dump_indices.end(), index) != d.dump_indices.end();
		const bool in_match = d.dump_matches && session.matches && (index == session.match_start || index == session.match_start + 300);
		if (!pbd::try_optional([&]
			{
				if (named || in_match)
				{
					// Every mapped data page of main memory, the RSX context/IO block and the stack, read through the sudo alias
					// before this boundary dispatches. Code pages stay out.
					const u32 count = write_memdump(engine.checkpoint.capture_directory / fmt::format("memdump-%u", index));
					pbd_session_log.warning("Memory snapshot at boundary %u: %u pages.", index, count);
				}
				if (!d.match_snapshot_ranges.empty() && session.enabled && session.matches && index == session.match_start)
				{
					const u32 count =
						write_memdump(engine.checkpoint.capture_directory / fmt::format("match-snapshot-%u-%u", session.matches, index), &d.match_snapshot_ranges);
					pbd_session_log.warning("Match snapshot %u at boundary %u: %u pages.", session.matches, index, count);
				}
			}))
			pbd_session_log.warning("Memory snapshot unavailable at boundary %u.", index);
	}
	if (d.late_index && index == d.late_index)
		tick_probe(tick, "late");
}

bool pbd::session_runtime::diagnostic_hooks::finish_hold_check(tick_dispatch& tick)
{
	auto& engine = tick.engine;
	auto& roundtrip = tick.engine.diagnostic.roundtrip;
	const u32 index = tick.index;
	if (!roundtrip.active || index != *engine.diagnostic.hold_index + 1 || roundtrip.phase != 2 || engine.reexecution.active() || !roundtrip.repeat_completed)
		return false;
	if (roundtrip.branch && roundtrip.pass == 1)
	{
		// The branch re-execution (different input) reached N+1. Record it, restore to N again and re-execute tick N
		// with the input script's input. Any rejection fails closed.
		const bool wrong_ok = read_pages(engine.checkpoint.pages.addresses(), roundtrip.pages_wrong);
		roundtrip.context_wrong = read_context(tick.ppu);
		roundtrip.battle_counters_mismatch = engine.rows.tick_at(index).battle_counters;
		roundtrip.wrong_repeat_completed = roundtrip.repeat_completed;
		roundtrip.wrong_injected = {u32{roundtrip.repeat_row.ports[0].injected_r3.value_or(0)}, u32{roundtrip.repeat_row.ports[1].injected_r3.value_or(0)}};
		u64 second_written = 0;
		if (!wrong_ok || !guest_locks_free() || roundtrip.clock_error || roundtrip.clock_replay != roundtrip.clock.size() ||
			!engine.checkpoint.memory.write_pages_voice_guarded(tick.ppu, engine.checkpoint.pages.addresses(), roundtrip.pages_n, second_written))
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
	const bool s2_ok = read_pages(engine.checkpoint.pages.addresses(), roundtrip.pages_s2);
	const auto context_s2 = read_context(tick.ppu);
	const auto& current_battle_counters = engine.rows.tick_at(index).battle_counters;
	u64 s1_s2 = 0, s1_s2_excluded = 0, n_s1 = 0, n_s1_excluded = 0;
	const auto spans =
		s2_ok ? engine.checkpoint.memory.byte_differences(engine.checkpoint.pages.addresses(), roundtrip.pages_s1, roundtrip.pages_s2, s1_s2, s1_s2_excluded) :
				std::string();
	static_cast<void>(
		engine.checkpoint.memory.byte_differences(engine.checkpoint.pages.addresses(), roundtrip.pages_n, roundtrip.pages_s1, n_s1, n_s1_excluded, false));
	const auto context_diff = context_differences(roundtrip.context_s1, context_s2);
	u64 s1_branch = 0, s1_branch_excluded = 0;
	u32 player_branch = 0;
	std::string branch_spans, branch_context;
	if (roundtrip.branch && roundtrip.pass == 2)
	{
		branch_spans = engine.checkpoint.memory.byte_differences(
			engine.checkpoint.pages.addresses(), roundtrip.pages_s1, roundtrip.pages_wrong, s1_branch, s1_branch_excluded);
		branch_context = context_differences(roundtrip.context_s1, roundtrip.context_wrong);
		for (usz i = 0; i < engine.checkpoint.pages.addresses().size(); i++)
			for (u32 o = 0; o < 4096; o++)
			{
				const u32 address = engine.checkpoint.pages.addresses()[i] + o;
				if (address >= game_address::actor(0) && address < game_address::actor(2) &&
					roundtrip.pages_s1[i * 4096 + o] != roundtrip.pages_wrong[i * 4096 + o])
					player_branch++;
			}
	}
	const auto record = pbd::json::object_writer{}
	                        .integer("schema", 1)
	                        .string("source", "tick_roundtrip_stage_b")
	                        .boolean("restored", true)
	                        .integer("hold_index", *engine.diagnostic.hold_index)
	                        .boolean("identity_restore_ok", roundtrip.identity_ok)
	                        .integer("identity_written_bytes", roundtrip.identity_written)
	                        .integer("identity_readback_differing_bytes", roundtrip.identity_diff)
	                        .integer("identity_readback_differing_excluded_bytes", roundtrip.identity_diff_excluded)
	                        .boolean("identity_context_equal", roundtrip.identity_context_equal)
	                        .boolean("restore_readback_ok", roundtrip.readback_ok)
	                        .integer("restore_readback_differing_bytes", roundtrip.readback_diff)
	                        .integer("restore_readback_differing_excluded_bytes", roundtrip.readback_diff_excluded)
	                        .integer("restored_bytes", roundtrip.restored_bytes)
	                        .integer("restore_ns", roundtrip.restore_ns)
	                        .boolean("locks_free_before_restore", roundtrip.locks_free)
	                        .integer("clock_recorded", roundtrip.clock.size())
	                        .integer("clock_replayed", roundtrip.clock_replay)
	                        .boolean("clock_error", roundtrip.clock_error)
	                        .boolean("repeat_completed", roundtrip.repeat_completed)
	                        .boolean("repeat_input_equal", roundtrip.repeat_equal)
	                        .boolean("s2_read", s2_ok)
	                        .integer("tick_changed_bytes_n_to_s1", n_s1)
	                        .integer("tick_changed_excluded_bytes", n_s1_excluded)
	                        .integer("s1_s2_differing_bytes", s1_s2)
	                        .integer("s1_s2_differing_excluded_bytes", s1_s2_excluded)
	                        .value("s1_s2_spans", '[' + spans + ']')
	                        .value("context_s1_s2_differences", '[' + context_diff + ']')
	                        .boolean("branch", roundtrip.branch)
	                        .integer("branch_raw", roundtrip.branch_raw)
	                        .boolean("branch_repeat_completed", roundtrip.wrong_repeat_completed)
	                        .integer_array("branch_injected", roundtrip.wrong_injected)
	                        .integer("s1_branch_differing_bytes", s1_branch)
	                        .integer("s1_branch_player_bytes", player_branch)
	                        .value("s1_branch_spans", '[' + branch_spans + ']')
	                        .value("branch_context_differences", '[' + branch_context + ']')
	                        .integer_array("witness_branch", roundtrip.battle_counters_mismatch)
	                        .integer_array("witness_s1", roundtrip.saved_battle_counters)
	                        .integer_array("witness_s2", current_battle_counters)
	                        .line();
	write_roundtrip_record(engine.checkpoint.capture_directory, record);
	return false;
}

bool pbd::session_runtime::diagnostic_hooks::restore_suspended(
	ppu_thread& ppu, const std::function<void()>& rewind, checkpoint_restore_result& result)
{
	if (ppu.state & cpu_flag::wait)
	{
		if (ppu.check_state())
			result.suspend_skipped = "stop_pending";
		else if (ppu.state & cpu_flag::wait)
			result.suspend_skipped = "still_waiting";
		if (result.suspend_skipped)
			return false;
	}
	const auto begin = session_clock::now();
	cpu_thread::suspend_all(&ppu, {}, rewind);
	result.suspend_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
	return true;
}

void pbd::session_runtime::diagnostic_hooks::compare_repeat(rollback_engine& engine, const update_sample& row)
{
	// The repeat of tick N: compared with its first execution, never published.
	auto& roundtrip = engine.diagnostic.roundtrip;
	const auto& first = engine.rows.sample_at(engine.reexecution.index());
	roundtrip.repeat_completed = row.completed;
	roundtrip.repeat_equal = row.completed && first.after_counter == row.after_counter;
	for (u32 port = 0; port < 2; port++)
	{
		const auto& a = first.ports[port];
		const auto& b = row.ports[port];
		roundtrip.repeat_equal = roundtrip.repeat_equal && a.injected_r3 == b.injected_r3 && a.latched == b.latched &&
		                         a.stored_held == b.stored_held && a.stored_rising == b.stored_rising;
	}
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
	if (call.engine.reexecution.active() && roundtrip.branch && roundtrip.pass == 1)
		row.raw[0] = roundtrip.branch_raw;
}

void pbd::session_runtime::diagnostic_hooks::choose_prediction(boundary& call, u32 index, update_sample& row)
{
	auto& engine = call.engine;
	const auto& d = engine.diagnostic;
	// The first pass of a forced correction's window uses the predicted port 0 input.
	if (!engine.reexecution.active() && engine.correction.enabled && engine.correction.window.ready() && engine.correction.window.contains(index))
		row.raw[0] = d.predict_raw;
	// Rolling: a tick not yet known at execution time "now" (the live boundary, or T during a correction) runs with the last
	// confirmed input at now - delay; known ticks run with the authoritative recorded input.
	if (d.roll_delay && index >= d.roll_begin && index < d.roll_end && !call.readiness().phase_lockstep(index))
	{
		const u32 now = engine.reexecution.active() ? engine.correction.window.at() : index;
		if (index + d.roll_delay > now && !call.readiness().all_known_at(now))
		{
			pbd::update_inputs confirmed = engine.rows.input_at(now - d.roll_delay);
			if (now - d.roll_delay < d.replay.values.size())
				confirmed = {static_cast<u16>(d.replay.values[now - d.roll_delay]), static_cast<u16>(d.replay.values[now - d.roll_delay] >> 16)};
			row.raw = {confirmed.p1, confirmed.p2};
		}
	}
}

bool pbd::session_runtime::diagnostic_hooks::ledger_trigger(tick_dispatch& tick)
{
	auto& engine = tick.engine;
	auto& match = tick.match;
	const auto& d = tick.engine.diagnostic;
	const u32 index = tick.index;
	if (!d.roll_delay || engine.reexecution.active() || engine.correction.window.open() || index < d.roll_begin + d.roll_delay)
		return false;
	// The authoritative input of tick T - delay is learned at this boundary; at a lockstep-entry boundary every tick below
	// it is known. Scan the unpublished known ticks for the earliest mismatch.
	const u32 first = std::max(index - d.roll_delay, engine.rows.published.load());
	const u32 known_end = tick.readiness().phase_lockstep(index) ? index : index - d.roll_delay + 1;
	u32 m = known_end;
	for (u32 t = first; t < known_end; t++)
	{
		const auto& executed = engine.rows.sample_at(t).raw;
		pbd::update_inputs truth = engine.rows.input_at(t);
		if (t < d.replay.values.size())
			truth = {static_cast<u16>(d.replay.values[t]), static_cast<u16>(d.replay.values[t] >> 16)};
		if (t < d.roll_end && (executed[0] != truth.p1 || executed[1] != truth.p2))
		{
			m = t;
			break;
		}
	}
	const bool roll = m < known_end;
	// Ticks before m (all known ticks when they matched) can never be re-executed again.
	tick.confirmed().publish_through(roll ? m : known_end);
	if (roll)
	{
		engine.correction.window.aim(index, index - m, tick.readiness().phase_lockstep(index));
		match.peer.prediction.corrections++;
	}
	return roll;
}

void pbd::session_runtime::diagnostic_hooks::append_poll_ages(pbd::json::object_writer& row, u32 port)
{
	// How old the sampled word is: since the game's newest cellPadGetData of the port, and since the host pad handlers'
	// newest completed poll. Microseconds, -1 = never seen.
	const s64 now_ns = static_cast<s64>(pbd::steady_ns());
	const s64 got_ns = g_pbd_pad_getdata_ns[port & 1].load(std::memory_order_relaxed);
	const s64 poll_ns = g_pbd_pad_poll_ns.load(std::memory_order_relaxed);
	row.integer("getdata_age_us", got_ns ? static_cast<s32>((now_ns - got_ns) / 1000) : -1)
		.integer("poll_age_us", poll_ns ? static_cast<s32>((now_ns - poll_ns) / 1000) : -1);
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

bool pbd::session_runtime::diagnostic_hooks::past_peer_window(u32 window_end, u32 arrival_delay, u32 index)
{
	return window_end && index >= window_end + arrival_delay;
}

u32 pbd::session_runtime::diagnostic_hooks::peer_window_end(const rollback_engine& engine)
{
	return engine.diagnostic.peer_window_end;
}

u16 pbd::session_runtime::diagnostic_hooks::predicted_word(const rollback_engine& engine)
{
	return engine.diagnostic.predict_raw;
}
