#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/diagnostics/pbd_diagnostic_session.h"
#include "test_switches.h"
#include "spectator_channel_fixture.h"
#include "local_fight_fixture.h"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/emulator/match/pbd_spectator_boundary_steps.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/session/pbd_segment_agreement.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/core/session/pbd_environment_names.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/RSX/RSXThread.h"

#include <fstream>
#include <future>
#include <string_view>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;
using pbd::test::restore_volume;

namespace
{
	// A watcher: no set and no other PC, and a healthy channel in `directory`. Its session's end puts back what the test
	// found.
	pbd::spectator::local_channel& watcher(peer_match_fixture& session, const std::filesystem::path& directory)
	{
		auto& engine = session.engine();
		auto& match = session.match();
		auto& spectator = session.spectator();
		match.lobby.set.reset();
		match.lobby.channel.reset();
		match.peer.enabled = false;
		engine.callback.release();
		spectator.channel = std::make_unique<pbd::spectator::local_channel>(directory, pbd::spectator::manifest{});
		spectator.saved_frame_limit_disabled = g_disable_frame_limit.load();
		spectator.saved_skip_draws = engine.pacing.skip_draws.load(std::memory_order_relaxed) != 0;
		spectator.saved_exact_withhold = engine.pacing.exact.load();
		session_mode::detail::window.closed_by_player.store(false);
		check(spectator.channel->healthy());
		return *spectator.channel;
	}

	// The watcher's first report, as the launcher reads it from the channel.
	json::json_value watch_report(const std::filesystem::path& directory)
	{
		const auto text = json::read_text(directory / "spectator-native-1.json");
		check(text.value);
		const auto parsed = json::json_parser(*text.value).parse();
		check(parsed.value);
		return *parsed.value;
	}
} // namespace

PBD_TEST(PbdWatchSession, TheChannelOwnsTheIntroAndTheEndOfEachGame)
{
	watch_fixture::sample_document f;
	peer_match_fixture session(f.directory);
	auto call = session.make_boundary();
	spectator_boundary_steps steps{call.watcher(), f.input};
	f.prepare();
	f.begin();
	check(f.input.awaiting_intro());
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(watch_fixture::test_hash));
	f.play(0, true);
	check(!f.input.awaiting_intro());
	f.play(1);
	f.control(R"("type":"end_game","gameNumber":1,"finalFrame":2)");
	session.engine().next_index = 2;
	// No scene or actor memory is mapped. The channel has seen both posts and the verified intro.
	check(!steps.observe_game_end() && f.input.between_games() && f.input.healthy());
	const auto ended = json::json_parser(f.report(5)).parse();
	check(ended.value && json::is(ended.value->find("type"), "ended") && json::is(ended.value->find("localObservation"), "source_end_only"));
	check(!ended.value->find("outcome") && !steps.observe_game_end());
	f.begin(2, 2);
	check(f.input.awaiting_intro() && !std::filesystem::exists(f.directory / "spectator-native-6.json"));
}

#ifdef PBD_DIAGNOSTIC_BUILD
PBD_TEST(PbdWatchSession, AnUnavailableExecutionTraceAllowsAdmissionWithoutReplacingAnExistingFile)
{
	watch_fixture::sample_document f;
	peer_match_fixture session(f.directory);
	auto& watch = session.spectator();
	const auto existing = f.directory / "kept.jsonl";
	std::ofstream(existing) << "old";
	for (const auto& path : {existing, f.directory / "missing" / "trace.jsonl"})
	{
		const auto text = env::to_utf8(path);
		pbd::test::test_switches switches{{"PBD_SPECTATOR_EXECUTED_TRACE", text}};
		check(!diagnostic_hooks::open_spectator_trace(watch));
		check(!watch.execution_file);
	}
	std::string line;
	std::getline(std::ifstream(existing), line);
	check(line == "old");
}

PBD_TEST(PbdWatchSession, AFailedExecutionTraceLeavesCommittedFramesPlayable)
{
	watch_fixture::sample_document f;
	peer_match_fixture session(f.directory);
	session.pc = supported_game::tick_complete;
	auto& engine = session.engine();
	engine.rows.inputs.resize(4);
	engine.rows.extend(false);
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0, 4);
	check(f.input.poll_input(watch_fixture::test_hash));
	auto& watch = session.spectator();
	watch.channel = std::make_unique<spectator::local_channel>(std::move(f.input));
	watch.expected = {0x40, 0x20};
	const auto path = env::to_utf8(f.directory / "executed.jsonl");
	pbd::test::test_switches switches{{"PBD_DIAGNOSTIC_TEST_MODE", "1"}, {"PBD_DIAGNOSTIC_TEST_FAIL_FILE", "executed.jsonl"},
		{"PBD_DIAGNOSTIC_TEST_FAIL_AFTER_BYTES", "0"}};
	auto& output = watch.execution_file.emplace();
	check(output.open(path));
	std::promise<void> release;
	check(output.start({}, [&](auto work)
		{
			return std::thread([ready = release.get_future(), work = std::move(work)]() mutable
				{
					ready.wait();
					work();
				});
		}));
	for (u32 i = 0; i < 4; ++i)
	{
		if (i == 2)
		{
			const auto pending = std::filesystem::file_size(f.directory / "executed.jsonl");
			release.set_value();
			output.stop();
			check(!pending && !output && std::filesystem::file_size(f.directory / "executed.jsonl") == 0);
		}
		watch.frame = watch.channel->reserve();
		check(watch.frame && watch.channel->verify_state(i, 1, 17, 0x8000004d + i, 7, {11, 22, 33}));
		auto& row = engine.rows.claim_sample(i);
		row.entry_seen = row.completed = true;
		row.raw = watch.expected;
		for (u32 port = 0; port < 2; ++port)
		{
			auto& word = row.ports[port];
			word.posted = true;
			word.stored_held = word.stored_rising = 0;
			word.injected_r3 = watch.expected[port];
			word.latched = {watch.expected[port], watch.expected[port]};
		}
		if (i == 3)
			row.ports[1].posted = false;
		tick_dispatch{session.make_boundary(), i, row}.commit_spectator();
		if (i < 3)
			check(!row.failure && engine.active.load() && watch.channel->consumed() == i + 1);
		else
			check(!engine.active.load() && watch.channel->reason() == "two_pad_readback_mismatch");
		check(static_cast<bool>(output) == (i < 2));
	}
}
#endif

PBD_TEST(PbdWatchSession, RewindSubtractsOnlyRowsThatReachedTheTrace)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.checkpoint.capture_directory = test.directory;
	session.match().peer.enabled = false;
	session.match().lobby.set.reset();
	engine.prepare_trace();
	check(engine.trace && engine.file.open(env::to_utf8(test.directory / "update-inputs.jsonl")));
	constexpr u32 through = 4097;
	engine.rows.inputs.resize(through);
	engine.rows.extend(false, true);
	for (u32 i = 0; i < through; ++i)
	{
		auto& row = engine.rows.claim_sample(i);
		row.completed = true;
		row.ports[0].injected_r3 = row.ports[1].injected_r3 = 0;
	}
	session.make_boundary().confirmed().publish_through(through);
	check(engine.trace->dropped() == 1);
	// Rewind over the lost copy and the preceding accepted copy. The retained prefix has no losses.
	auto& takeover = session.playback().takeover;
	takeover.rewind_from = through;
	takeover.rewind_to = through - 2;
	engine.rows.publish(takeover.rewind_to);
	takeover.rewind_request.store(1);
	engine.callback.release();
	session.runtime.finish(session_runtime::user_stopped);
	auto writer = session.make_record_writer();
	writer.announce_end = [](u32) {};
	writer.run();
	check(!writer.output_bad && takeover.rewind_ack.load() == 1);
	check(writer.completed == through - 2 && writer.injected_total == 2 * (through - 2));
}

PBD_TEST(PbdWatchSession, LostRawTraceDoesNotCancelPlaybackOrBlockARewind)
{
	for (const std::string_view mode : {"PBD_REPLAY_V2_GAME", "PBD_SPECTATOR_CHANNEL", "PBD_UPDATE_TAPE"})
	{
		lobby_test_state::sample_document test;
		const std::array keys{mode};
		const configuration::environment settings(keys, [](std::string_view)
			{
				return "recording";
			});
		peer_match_fixture session(test.directory, settings);
		auto& engine = session.engine();
		engine.checkpoint.capture_directory = test.directory;
		session.match().peer.enabled = false;
		engine.callback.release();
		engine.rows.claim_sample(0).completed = true;
		engine.rows.published.store(1);
		const bool playback = mode != "PBD_UPDATE_TAPE";
		if (playback)
		{
			session.playback().takeover.rewind_to = 1;
			session.playback().takeover.rewind_request.store(1);
		}
		engine.reason.store(session_runtime::user_stopped);
		auto writer = session.make_record_writer();
		bool failed = false;
		u32 ended = session_runtime::collecting;
		writer.fail_output = [&]
		{
			failed = true;
		};
		writer.publish_end = [&](u32 reason)
		{
			ended = reason;
		};
		// No output file is open. The first row therefore fails, even though the input was posted.
		writer.run();
		check(writer.output_bad && failed == !playback);
		check(ended == (playback ? session_runtime::user_stopped : session_runtime::output_failed));
		if (playback)
			check(engine.written_through.load() == 1 && session.playback().takeover.rewind_ack.load() == 1);
	}
}

PBD_TEST(PbdWatchSession, MissingCounterDoesNotChooseOrCancelTheRecordedWords)
{
	pbd::test::local_fight_fixture session;
	session.practice().enabled = false;
	auto& game = session.start_recorded_game();
	game.anchor = 30;
	const std::array<u16, 2> recorded{0x0080, 0x0010};
	game.inputs.push_back({1, 4, recorded});
	session.engine().session.segments.last_scene[0] = supported_game::scene::round_play;
	check(vm::dealloc(counter_address & ~0xffffu) == 0x10000);
	update_sample row{};
	check(!session.make_boundary().choose_direct_input(30, row));
	check(row.raw == recorded);
}

PBD_TEST(PbdWatchSession, AnUnwritableGeneratorFlagAtLoadDoesNotBlameTheCharacterPanel)
{
	lobby_test_state::sample_document test;
	pbd::test::round_call_memory memory;
	peer_match_fixture session(test.directory);
	const restore_volume volume;
	watcher(session, test.directory);
	session.owner->gpr[13] = 0x10097000;
	auto& engine = session.engine();
	engine.session.seed_set = true;
	engine.session.seed = 77;
	auto call = session.make_boundary();
	const pbd::test::running_ppu guest{*session.owner};
	check(call.segments().replay_segment_change({supported_game::scene::resource_load, 0}));
	check(guest.has_share() && !engine.active.load() && !engine.session.generator_syncs && !engine.session.random_panel_syncs);
	check(engine.guard_failure.load() && std::string_view(engine.guard_failure.load()) == "session_generator_sync");
}

// The launcher can close the process without ever tearing down the session.
PBD_TEST(PbdWatchSession, AClosedWindowStopsTheWatchAndAnEarlierGuardKeepsItsName)
{
	for (const bool guard_failed_first : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		const restore_volume volume;
		watcher(session, test.directory);
		auto& engine = session.engine();
		engine.status_directory = engine.checkpoint.capture_directory = test.directory;
		session.spectator().quiet = true;
		if (guard_failed_first)
		{
			session.engine().guard_failure.store("emulation_generation_changed");
			session.runtime.finish(session_runtime::guard_failed);
		}
		session_mode::note_window_closed();
		session.runtime = thread_state::aborting;
		auto writer = session.make_record_writer();
		const auto ended = test.directory / "session-ended.json";
		writer.announce_end = [&, announce = writer.announce_end](u32 reason)
		{
			announce(reason);
			check(!std::filesystem::exists(ended));
			check(std::filesystem::exists(test.directory / "spectator-native-1.json"));
		};
		writer.run();
		check(std::filesystem::exists(ended) && !session.finalized());
		const auto report = watch_report(test.directory);
		check(json::is(report.find("type"), guard_failed_first ? "refused" : "stopped"));
		check(json::is(report.find("reason"), guard_failed_first ? "emulation_generation_changed" : "window_closed"));
		session.runtime = thread_state::finished;
		session.runtime = thread_state::destroying_context;
		check(session.finalized() && !std::filesystem::exists(test.directory / "spectator-native-2.json"));
	}
}

// The player closes the window while the watcher waits for its next input, alone or after the session's record
// writer failed.
PBD_TEST(PbdWatchSession, AWindowClosedDuringTheInputWaitStopsTheWatchUnlessTheSessionEndedFirst)
{
	for (const bool writer_failed_first : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& watch = watcher(session, test.directory);
		if (writer_failed_first)
			session.runtime.finish(session_runtime::output_failed);
		session_mode::note_window_closed();
		session.owner->state += cpu_flag::exit;
		auto call = session.make_boundary();
		session_runtime::spectator_boundary_steps steps{call.watcher(), watch};
		check(steps.check_input_deadline());
		const auto report = watch_report(test.directory);
		check(json::is(report.find("type"), writer_failed_first ? "refused" : "stopped"));
		check(json::is(report.find("reason"), writer_failed_first ? "output_failed" : "window_closed"));
	}
}

// The launcher's STOP arrives while the watcher waits for inputs that do not come.
PBD_TEST(PbdWatchSession, AStopIsAnsweredInTheInputWait)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& watch = watcher(session, test.directory);
	const auto flag = test.directory / "STOP.flag";
	std::ofstream(flag) << "stop";
	session.engine().stop_file.name(flag);
	session.engine().stop_file.look();
	check(session.engine().stop_file.written());
	// Without an answer to the STOP, the wait would end here as a torn down emulation does.
	session.owner->state += cpu_flag::exit;
	auto call = session.make_boundary();
	session_runtime::spectator_boundary_steps steps{call.watcher(), watch};
	check(steps.wait_input());
	check(session.engine().reason.load() == session_runtime::user_stopped, "the watch did not end as a stop");
}

namespace
{
	void check_watch_pacing(bool standby)
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& spectator = session.spectator();
		engine.correction.frames = session_runtime::replayed_frames::withheld;
		session.initialize_pacing();
		check(engine.pacing.exact.load() == 1);
		if (standby)
			spectator.standby = test.directory;
		else
			watcher(session, test.directory);
		spectator.saved_exact_withhold = engine.pacing.suspend_exact_withhold();
		session.initialize_pacing();
		check(engine.pacing.exact.load() == 0, "a watch withholds frames during startup");
		check(spectator.saved_exact_withhold == 1);
	}
} // namespace

PBD_TEST(PbdWatchSession, WatchStartupKeepsExactWithholdSuspended)
{
	check_watch_pacing(false);
}

PBD_TEST(PbdWatchSession, StandbyStartupKeepsExactWithholdSuspended)
{
	check_watch_pacing(true);
}

PBD_TEST(PbdWatchSession, ASharedReplayDropsExactWithholdWhenItBindsToALiveSet)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& spectator = session.spectator();
	auto& playback = session.playback();
	auto& match = session.match();
	engine.rows.inputs.resize(replay_standby::history_extent);
	engine.rows.extend(playback.match_replay.requested, true);
	match.peer.enabled = false;
	engine.correction.frames = session_runtime::replayed_frames::withheld;
	playback.replay.controls = playback.rewind.enabled = true;
	playback.replay.takeover = playback.replay.takeover_fast = true;
	spectator.standby = test.directory;
	spectator.saved_exact_withhold = engine.pacing.suspend_exact_withhold();
	session.initialize_pacing();
	check(engine.pacing.exact.load() == 1, "a held replay needs exact timing for rewind");
	spectator.standby.reset();
	auto call = session.make_boundary();
	call.watcher().watch_live_set();
	check(!playback.replay.takeover_fast && !playback.rewind.enabled);
	check(engine.pacing.exact.load() == 0, "a live set kept the held replay's timing");
}

PBD_TEST(PbdWatchSession, AWatchCannotAlsoReadRecordedInputs)
{
	for (bool replay : {false, true})
	{
		const configuration::environment settings(configuration::names,
			[replay](std::string_view key) -> const char*
			{
				if (key == "PBD_SPECTATOR_CHANNEL")
					return "watch";
				if (key == "PBD_REPLAY_V2_GAME" && replay)
					return "recording";
				return nullptr;
			});
		replay_pacing::channel pacing;
		auto engine = std::make_unique<session_runtime::rollback_engine>(pacing, settings);
		engine->session.enabled = engine->session.start_skip = engine->session.gate.enabled = true;
		engine->round_lifecycle = engine->checkpoint.tick = true;
		engine->battle_clock.enable(2, 79'800'000);
		auto match = std::make_unique<session_runtime::peer_match>();
		auto playback = std::make_unique<session_runtime::replay_playback>();
		auto practice = std::make_unique<session_runtime::practice_state>();
		const bool watching = session_runtime::watcher_mode(*engine, match->peer.enabled, playback->replay, practice->enabled);
		check(watching == !replay, replay ? "a watch accepted recorded inputs" : "a live watch failed");
	}
}

PBD_TEST(PbdWatchSession, AQuietWatchRetiresHistoryAndCountsWithoutTraceCopies)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	session.match().lobby.set.reset();
	session.match().peer.enabled = false;
	session.spectator().quiet = true;
	engine.prepare_trace(session.spectator().quiet);
	auto writer = session.make_record_writer();
	check(!engine.trace && !writer.data.shared.trace && !engine.trace_missing);
	auto call = session.make_boundary();
	call.watcher().watch_live_set();
	constexpr u32 last = rollback_session::max_updates - 1;
	engine.rows.published.store(last);
	auto& row = engine.rows.claim_sample(last);
	row.completed = true;
	row.ports[0].injected_r3 = row.ports[1].injected_r3 = 0;
	call.confirmed().publish_through(last + 1);
	check(!engine.written_through.load() && !call.reclaim_session_history(last + 1));
	engine.rows.claim_sample(last + 1 + last) = {};
	engine.callback.release();
	session.runtime.finish(session_runtime::user_stopped);
	writer.data.settings.session_enabled = false;
	writer.announce_end = [](u32) {};
	writer.run();
	check(!writer.output_bad && writer.written == last + 1 && writer.completed == 1 && writer.injected_total == 2);
}

PBD_TEST(PbdWatchSession, AWatchOutlastsItsInputScript)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	// A watcher's game is started with a neutral script of one lap of updates, and it has no peer.
	engine.rows.inputs.resize(rollback_session::max_updates);
	match.lobby.set.reset();
	match.peer.enabled = false;
	engine.prepare_trace();
	auto writer = session.make_record_writer();
	engine.rows.roll_watch_history(playback.match_replay.requested);
	auto call = session.make_boundary();
	constexpr u32 last = rollback_session::max_updates - 1;
	engine.rows.published.store(last);
	auto& row = engine.rows.claim_sample(last);
	row.completed = true;
	call.complete_live_row(last, row);
	check(engine.active.load() && engine.rows.published.load() == last + 1, "the watch ended where its script does");
	check(engine.written_through.load() == 0 && writer.data.shared.trace);
	check(!call.reclaim_session_history(last + 1), "the stalled writer held watch history");
	engine.rows.claim_sample(last + 1 + last) = {};
	unsigned copies = 0;
	writer.data.shared.trace->consume([&](const trace_snapshot& captured)
		{
			check(captured.index == last && captured.row.completed);
			++copies;
			return true;
		});
	check(copies == 1 && engine.active.load());
}

// The launcher's shared replay game bound to a live set rather than a completed game. It was set up to keep a
// replay's every row; as a watch it lasts as long as the set, so its history rolls as an ordinary watcher's does.
PBD_TEST(PbdWatchSession, ALiveWatchInTheSharedReplayGameRollsItsHistory)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	auto& spectator = session.spectator();
	engine.rows.inputs.resize(replay_standby::history_extent);
	engine.rows.extend(playback.match_replay.requested, true);
	match.peer.enabled = false;
	playback.replay.controls = playback.rewind.enabled = true;
	auto call = session.make_boundary();
	check(engine.rows.extent() == replay_standby::history_extent && !engine.rows.session_history_rolling);
	spectator.quiet = true;
	auto writer = session.make_record_writer();
	const u32 first_extra = engine.rows.extent();
	check(!writer.data.rows.contains(first_extra));
	call.watcher().watch_live_set();
	check(engine.rows.extent() == 0x7fff0000u && engine.rows.session_continuous && engine.rows.session_history_rolling,
		"a live watch in the replay game keeps a replay's finite history and ends at its last row");
	check(!playback.replay.controls && !playback.rewind.enabled,
		"a live watch kept a replay's local controls");
	engine.rows.claim_sample(first_extra).completed = true;
	engine.rows.published.store(first_extra + 1);
	check(writer.write_row(first_extra, nullptr), "the writer stopped at the replay limit");
	check(writer.completed == 1);
	check(!writer.data.rows.contains(0), "the writer can still read a retired row");
}

// The record writer starts with the session, before the replay game's first boundary binds it to a live set.
// A replay keeps its last row, but a watch's rows go on past it; a writer that refuses them ends the watch with
// output_failed at update 101,024, about 28 minutes in.
PBD_TEST(PbdWatchSession, ALiveWatchInTheSharedReplayGameIsRecordedPastTheReplaysLastRow)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	engine.rows.inputs.resize(replay_standby::history_extent);
	engine.rows.extend(playback.match_replay.requested, true);
	match.peer.enabled = false;
	const auto writer = session.make_record_writer();
	constexpr u32 past = replay_standby::history_extent;
	check(!writer.data.rows.contains(past), "a replay's records reach past its last row");
	auto call = session.make_boundary();
	call.watcher().watch_live_set();
	engine.rows.claim_sample(past).completed = true;
	engine.rows.published.store(past + 1);
	check(writer.data.rows.contains(past) && writer.data.rows.sample_at(past).completed,
		"the record writer refused a live watch's row past the replay's last row");
}

// A watcher follows the holes the players' own alignment leaves and refuses a longer one.
PBD_TEST(PbdWatchSession, AWatchRefusesAHoleNoPlayersGameCouldMake)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& watch = watcher(session, test.directory);
	engine.rows.roll_watch_history(false);
	engine.next_index = 100;
	auto call = session.make_boundary();
	session_runtime::spectator_boundary_steps steps{call.watcher(), watch};
	constexpr u32 longest = session_runtime::max_updates / 2;
	check(steps.follows(100) && steps.follows(101) && steps.follows(100 + longest));
	check(!steps.follows(99) && !steps.follows(101 + longest) && !steps.follows(0x7ffeffff) && !steps.follows(~u32{0}));

	engine.battle_clock.enable(2, 60'000);
	engine.battle_clock.start_at(1'000'000);
	engine.rows.claim_tick(99).battle_counters[1] = 37;
	engine.carried.consumer_offset = -4;
	const auto next_time = engine.battle_clock.time_at(100);
	check(steps.follows(103));
	engine.align_boundary(103);
	check(engine.next_index == 103 && engine.battle_clock.time_at(103) == next_time);
	check(engine.rows.tick_at(102).battle_counters[1] == 37 && engine.carried.consumer_offset == -7);
	check(!engine.rows.sample_at(102).completed);
	engine.align_boundary(103);
	check(engine.battle_clock.time_at(103) == next_time && engine.carried.consumer_offset == -7);
}

PBD_TEST(PbdWatchSession, AFlowCounterIsVerifiedOnlyWhenReadIncludingZero)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.rows.inputs.resize(64);
	engine.rows.extend(false);
	auto& tick = engine.rows.claim_tick(3);
	tick.read = true;
	for (const u32 actual : {0u, 42u})
	{
		tick.frame_counter = actual;
		const auto facts = session_runtime::sync_facts_at(engine.rows, 7, 3);
		check(facts.verified && facts.counter == actual);
	}
	tick.frame_counter.reset();
	check(!session_runtime::sync_facts_at(engine.rows, 7, 3).verified);
	check(tick.read && engine.reason.load() == collecting);
}

// A watcher's own state that could not be read goes to the comparison as unread, not to a refusal before it.
PBD_TEST(PbdWatchSession, AnUnreadStateRegionReachesTheComparison)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& watch = watcher(session, test.directory);
	engine.rows.inputs.resize(rollback_session::max_updates);
	engine.rows.roll_watch_history(false);
	const u32 index = 0;
	auto& tick = engine.rows.claim_tick(index);
	tick.read = true;
	tick.frame_counter = 0;
	tick.combat = {pbd::confirmed_hash::unread_region, 2, 3};
	auto call = session.make_boundary();
	session_runtime::tick_dispatch dispatch{call, index, engine.rows.claim_sample(index)};
	check(dispatch.verify_spectator_replay());
	// This watcher holds no input, which is all the channel has against the row.
	check(watch.reason() == "state_without_input", "the row was refused before it was compared");
}

// The record of an update whose state regions could not all be read still counts: each such region says so itself.
PBD_TEST(PbdWatchSession, AnUnreadStateRegionDoesNotVoidItsUpdatesRecord)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.rows.inputs.resize(64);
	engine.rows.extend(false);
	auto& tick = engine.rows.claim_tick(3);
	tick.read = true;
	tick.frame_counter = 0;
	tick.combat_read = tick.generator_read = false;
	tick.combat = {1, pbd::confirmed_hash::unread_region, 3};
	const auto facts = session_runtime::sync_facts_at(engine.rows, 7, 3);
	check(facts.verified && facts.combat == tick.combat);
}

PBD_TEST(PbdWatchSession, ProbesFollowTheWatchedGamesRecordedLookahead)
{
	watch_fixture::sample_document first, second;
	peer_match_fixture session(first.directory);
	auto& engine = session.engine();
	engine.rows.inputs.resize(2);
	engine.rows.extend(false);
	engine.throw_break.configure_playback(true);
	first.prepare();
	first.begin();
	second.prepare();
	second.begin(1, 0, nullptr, true, watch_fixture::fixed_picks + R"("throwBreakLookahead":{"version":2,"left":2,"right":1},)");
	for (u32 index = 0; index < 2; ++index)
	{
		auto& input = index ? second.input : first.input;
		session.spectator().channel = std::make_unique<spectator::local_channel>(std::move(input));
		auto& row = engine.rows.claim_sample(index);
		row.raw = {0x40, 0x20};
		tick_dispatch{session.make_boundary(), index, row}.begin_throw_break_tick();
		check(!row.failure && engine.throw_break.executing.has_value() == (index == 1));
		check(row.throw_break[0].lookahead == index * 2 && row.throw_break[1].lookahead == index);
	}
}
