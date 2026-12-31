#include "failing_allocations.h"
#include "release_on_exit.h"
#include "peer_match_fixture.h"
#include "local_fight_fixture.h"
#include "Emu/PBD/emulator/diagnostics/pbd_diagnostic_session.h"
#include "test_switches.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/replay/pbd_takeover_restore_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/rollback/pbd_row_records.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"

#include <fstream>
#include <latch>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace pbd;
using pbd::test::check;
using pbd::test::peer_match_fixture;

PBD_TEST(PbdSessionRecords, AFinitePeerTapeIncludesItsLastLockstepMenuInput)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	engine.checkpoint.capture_directory = engine.status_directory = test.directory;
	const auto file = test.directory / "updates.jsonl";
	check(engine.file.open(env::to_utf8(file), fs::rewrite));
	engine.throw_break.configure_peer(throw_break::setting::on, true, 4u);
	peer.live.enabled = peer.prediction.use_arrived = true;
	peer.delay.input_delay = 4;
	engine.rows.peer_remote_arrival.fill(0);
	engine.session.segments.last_scene_valid = true;
	engine.session.segments.last_scene = {supported_game::scene::character_select, 0};
#ifdef PBD_DIAGNOSTIC_BUILD
	peer.window_begin = 0;
	engine.diagnostic.peer_window_end = 1;
#endif
	std::chrono::milliseconds waited{};
	peer.link.wait_between_notices = [&](auto interval)
	{
		waited += interval;
	};
	const auto count = engine.rows.extent();
	for (u32 index = 0; index < count; ++index)
	{
		auto& row = engine.rows.claim_sample(index);
		session_runtime::tick_dispatch tick{session.make_boundary(), index, row};
		tick.ppu.state += cpu_flag::wait;
		if (index + 1 == count)
			check(tick.final_at_once(index) && tick.readiness().lookahead_arrived(index));
		engine.rows.lockstep_ticks.claim(index) = 1;
		engine.rows.claim_match(index) = 0;
		engine.rows.live_fixed.claim(index) = 1;
		engine.update_active = row.entry_seen = row.completed = true;
		for (auto& port : row.ports)
		{
			port.injected_r3 = 0;
			port.posted = true;
		}
		tick.begin_throw_break_tick();
		tick.complete_row(index, row);
	}
	check(waited == std::chrono::milliseconds(50) && engine.reason.load() == session_runtime::update_limit);
	check(engine.rows.published.load() == count && engine.rows.published_steps == count && !engine.update_active);
	engine.callback.release();
	auto writer = session.make_record_writer();
	writer.run();
	engine.file.close();
	check(writer.written == count && writer.completed == count && writer.injected_total == 2 * count);
	std::ifstream rows(file);
	std::string line;
	for (u32 index = 0; index < count; ++index)
		check(std::getline(rows, line) && line.find("\"type\":\"update\"") != std::string::npos);
	check(std::getline(rows, line) && line.find("\"status\":\"complete\"") != std::string::npos);
	check(!std::getline(rows, line));
}

PBD_TEST(PbdSessionRecords, AFailedSummaryIsCountedAndTheNextGameStillWrites)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.status_directory = test.directory / "later";
	auto writer = session.make_record_writer();
	check(engine.pending_summaries.push([]
		{
			return "first";
		}));
	writer.drain_summaries(false);
	check(engine.pending_summaries.dropped() == 1 && !engine.pending_summaries.disabled());
	check(std::filesystem::create_directory(engine.status_directory));
	check(engine.pending_summaries.push([]
		{
			return "second";
		}));
	writer.drain_summaries(false);
	fs::file reader(env::to_utf8(engine.status_directory / "match-summaries.jsonl"), fs::read);
	check(reader && reader.to_string() == "second\n");
	check(engine.pending_summaries.dropped() == 1);
}

PBD_TEST(PbdSessionRecords, TheNextGameCanFinishWhileTheFirstSummaryIsBeingWritten)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.status_directory = test.directory;
	const auto file = test.directory / "match-summaries.jsonl";
	const auto finish_game = [&](u32 game)
	{
		engine.writes.start_match();
		engine.match_summary.start(game, 2, 3, 4);
		session_runtime::finish_match_summary(engine, session.match().peer, true);
	};
	finish_game(1);
	check(!engine.pending_summaries.dropped() && !std::filesystem::exists(file));
	std::latch writing{1}, release{1};
	bool entered = false;
	std::jthread stalled([&]
		{
			engine.pending_summaries.consume([&](const std::string& text)
				{
					if (!writing.try_wait())
					{
						entered = true;
						writing.count_down();
						release.wait();
					}
					return engine.match_summary_file.append(file, text);
				});
			if (!entered)
				writing.count_down();
		});
	pbd::test::release_on_exit unblock([&] { release.count_down(); });
	writing.wait();
	check(entered);
	finish_game(2);
	unblock.finish();
	stalled.join();
	finish_game(3);
	session.make_record_writer().drain_summaries(false);
	// The append handle stays open across games and needs delete sharing on Windows.
	fs::file reader(env::to_utf8(file), fs::read);
	check(reader);
	std::istringstream rows(reader.to_string());
	std::string line;
	for (u32 game = 1; game <= 3; ++game)
	{
		check(std::getline(rows, line));
		check(line.find("\"game\":" + std::to_string(game)) != std::string::npos);
	}
	check(!std::getline(rows, line));
}

PBD_TEST(PbdSessionRecords, AnInterruptedGameIsOnDiskBeforeTheEndAndOnlyOnce)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.session.failstop = true;
	engine.checkpoint.capture_directory = engine.status_directory = test.directory;
	const auto summary = test.directory / "match-summaries.jsonl";
	const auto trace = test.directory / "update-inputs.jsonl";
	check(engine.file.open(env::to_utf8(trace), fs::rewrite));
	engine.writes.start_match();
	engine.match_summary.start(7, 2, 3, 4);
	auto writer = session.make_record_writer();
	writer.drain_summaries(false);
	check(engine.match_summary.active && !std::filesystem::exists(summary));
	session.runtime.finish(session_runtime::user_stopped);
	engine.callback.release();
	const auto check_summary = [&]
	{
		fs::file reader(env::to_utf8(summary), fs::read);
		check(reader);
		std::istringstream rows(reader.to_string());
		std::string line;
		check(std::getline(rows, line));
		check(line.find("\"game\":7") != std::string::npos && line.find("\"completed\":false") != std::string::npos);
		check(!std::getline(rows, line));
	};
	writer.drain_summaries = [&, drain = writer.drain_summaries](bool ending)
	{
		drain(ending);
		if (ending)
		{
			check(!std::filesystem::file_size(trace) && !std::filesystem::exists(test.directory / "session-ended.json"));
			check_summary();
		}
	};
	writer.run();
	check(!engine.match_summary.active && !session.finalized() && std::filesystem::exists(test.directory / "session-ended.json"));
	session.runtime = thread_state::destroying_context;
	check_summary();
}

PBD_TEST(PbdSessionRecords, HealthKeepsTheLastConfirmedBattleAcrossSlotReuse)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.rows.session_continuous = engine.rows.session_history_rolling = true;
	engine.rows.extend(false);
	auto writer = session.make_record_writer();
	auto call = session.make_boundary();
	check(!writer.data.published_battle());
	engine.rows.claim_match(0) = 1;
	call.confirmed().publish_through(1);
	check(writer.data.published_battle());
	// Force reuse between publication and the health read without waiting for a full lap.
	engine.rows.claim_match(rollback_session::max_updates) = 0;
	check(!engine.rows.match_at(0) && writer.data.published_battle());
	call.confirmed().publish_through(2);
	check(!writer.data.published_battle());
}

PBD_TEST(PbdSessionRecords, AFailedMarkerWorkerDoesNotInvalidateTheSeededStart)
{
	lobby_test_state::sample_document test;
	const pbd::test::test_switches settings{{"PBD_MATCH_REPLAY_RECORD", "1"}, {"PBD_MATCH_REPLAY_RECIPE_SHA256", std::string(64, 'c')},
		{"PBD_MATCH_REPLAY_STATE_SHA256", std::string(64, 'b')}, {"PBD_MATCH_REPLAY_CLEAN_STATE", env::to_utf8(test.directory / "clean.SAVESTAT")}};
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.session.seed_set = engine.round_lifecycle = true;
	engine.session.seed = 77;
	session_runtime::configure_match_replay(engine, session.playback());
	auto& recording = session.playback().match_replay;
	check(recording.requested && !recording.setup_error);
	auto& file = session.match().peer.file;
	check(file.open(env::to_utf8(test.directory / "peer-transport.jsonl")));
	check(!file.start({}, [](auto) -> std::thread
		{
			throw std::runtime_error("no worker");
		}));
	session.make_boundary().start_match_recording();
	check(recording.attempted && recording.refused && recording.setup_error && std::string_view(recording.setup_error) == "marker_write_failed");
	check(engine.active.load() && !session.match().peer.fault);
}

PBD_TEST(PbdSessionRecords, OnlyMeasuredGamesRecordPredictedAndReplayedFrames)
{
	constexpr std::string_view keys[]{"PBD_MEASUREMENT"};
	for (const bool measured : {false, true})
	{
		lobby_test_state::sample_document test;
		const configuration::environment settings(keys, [measured](std::string_view)
			{
				return measured ? "1" : "0";
			});
		peer_match_fixture session(test.directory, settings);
		auto& engine = session.engine();
		auto& match = session.match();
		auto call = session.make_boundary();
		match.peer.window_begin = 0;
		engine.correction.row_text = "unused";
		session_runtime::update_sample row{};
		row.completed = true;
		row.counter_gap = true;
		row.before_counter = 98;
		const auto before = engine.pacing.replay_completed.load();
		session_runtime::write_predicted_row(engine.configuration, engine.correction, 0, row);
		session_runtime::write_corrected_row(engine.configuration, engine.correction, engine.pacing, 0, row);
		check(engine.correction.row_text == "unused" && engine.pacing.replay_completed.load() == before + 1);
		check(engine.correction.open_journal(test.directory));
		call.complete_live_row(0, row);
		check(engine.next_index == 1 && engine.rows.published.load() == 0, "a prediction escaped before confirmation");
		const bool predicted = engine.correction.row_text.starts_with(R"({"type":"predicted_update",)");
		const auto replayed = engine.pacing.replay_completed.load();
		session_runtime::write_corrected_row(engine.configuration, engine.correction, engine.pacing, engine.reexecution.index(), row);
		check(engine.pacing.replay_completed.load() == replayed + 1, "the replay did not advance");
		check(engine.correction.file.finish(std::chrono::seconds(5)));
		engine.correction.file.close();

		std::ifstream stream(test.directory / "tick-correction.jsonl");
		std::string line;
		unsigned predictions = 0, corrections = 0, summaries = 0;
		while (std::getline(stream, line))
		{
			if (line.starts_with(R"({"type":"predicted_update",)") || line.starts_with(R"({"type":"corrected_update",)"))
				check(line.find(R"("after_counter":null,"input_counter_gap":true)") != std::string::npos);
			if (line.starts_with(R"({"type":"corrected_update",)"))
				check(line.find(R"("before_counter":null)") != std::string::npos);
			predictions += line.starts_with(R"({"type":"predicted_update",)");
			corrections += line.starts_with(R"({"type":"corrected_update",)");
			summaries += line.starts_with(R"({"type":"correction_journal_end",)");
		}
		check(stream.eof() && summaries == 1, "missing journal summary");
		if (measured)
		{
			check(predicted && predictions == 1 && corrections == 1, "the frame trace lost a tick");
			continue;
		}
		check(!predicted && engine.correction.row_text == "unused" && !predictions && !corrections,
			"an unmeasured game formatted a per-frame correction record");
	}
}

PBD_TEST(PbdSessionRecords, PracticeReusesOnlyRetiredFrames)
{
	auto rows = std::make_unique<session_runtime::tick_rows>();
	auto& frames = rows->practice_window;
	constexpr u32 last = 0xffffffffu;
	check(rows->slot(last) == last, "a session wrapped the frame number");

	rows->practice_continuous = true;
	const u32 first = rows->slot(last);
	check(first == frames.capacity - 1 && frames.claim(first, 0), "first Practice row");
	check(!frames.claim(last, first) && frames.owns(first), "the writer still owns the first row");
	check(frames.claim(last, first + 1) && frames.owns(last) && !frames.owns(first), "reused Practice row");
}

PBD_TEST(PbdSessionRecords, QuietPracticeReusesPublishedSlotsWhileHealthOutputIsBlocked)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& rows = engine.rows;
	rows.practice_continuous = true;
	check(rows.practice_window.claim(0, 0));
	rows.claim_sample(0).completed = true;
	rows.publish(1);
	auto call = session.make_boundary();
	constexpr u32 next = 2048;
	check(!call.claim_practice_history(next));
	check(rows.contains(next) && !rows.contains(0) && !rows.sample_at(next).completed);
	check(engine.written_through.load() == 0 && engine.active.load());
}

PBD_TEST(PbdSessionRecords, PracticeRestartReachesTheWriterInFull)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& playback = session.playback();
	auto call = session.make_boundary();
	auto writer = session.make_record_writer();
	// The writer has no thread here. Acknowledge its first request so the handoff can finish.
	auto& takeover = playback.takeover;
	takeover.rewind_ack.store(1);
	session_runtime::takeover_restore_steps restore{call.replays(), takeover.keyframe, {},
		replay_takeover::action::practice_restart, replay_takeover::owner::practice, 9};
	check(restore.rewind_record_writer());
	check(writer.data.rewind.request.load() == 1);
	check(std::string_view(writer.data.rewind.action.data()) == "practice_restart",
		"the session writer shortened the Practice restart name");
}

PBD_TEST(PbdSessionRecords, ReplayMarkersThatCannotBeKeptRefuseOnlyTheRecording)
{
	lobby_test_state::sample_document test;
	const pbd::test::test_switches settings{{"PBD_MATCH_REPLAY_RECORD", "1"}, {"PBD_MATCH_REPLAY_RECIPE_SHA256", std::string(64, 'c')},
		{"PBD_MATCH_REPLAY_STATE_SHA256", std::string(64, 'b')}, {"PBD_MATCH_REPLAY_CLEAN_STATE", env::to_utf8(test.directory / "clean.SAVESTAT")}};
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.session.seed_set = engine.round_lifecycle = true;
	engine.session.seed = 77;
	engine.rows.samples.resize(rollback_session::max_updates);
	bool failed = false;
	try
	{
		// The two marker arrays are the only blocks this large that the setting up asks for.
		const pbd::test::failing_allocations short_of_memory{rollback_session::max_updates};
		session_runtime::configure_match_replay(engine, session.playback());
	}
	catch (const std::bad_alloc&)
	{
		failed = true;
	}
	check(!failed, "a recording's markers ended the match setup");
	auto& recording = session.playback().match_replay;
	check(recording.requested && !recording.setup_error);
	session.make_boundary().start_match_recording();
	check(recording.attempted && recording.refused && std::string_view(recording.setup_error) == "replay_memory_unavailable");
	check(engine.active.load() && !session.match().peer.fault);
}

PBD_TEST(PbdSessionRecords, RecordingInputsThatCannotBeBuiltCostOnlyTheRecording)
{
	lobby_test_state::sample_document test;
	const pbd::test::test_switches settings{{"PBD_MATCH_REPLAY_RECORD", "1"}, {"PBD_MATCH_REPLAY_RECIPE_SHA256", std::string(64, 'c')},
		{"PBD_MATCH_REPLAY_STATE_SHA256", std::string(64, 'b')}, {"PBD_REPLAY_V2_RECORD", "1"},
		{"PBD_TICK_TRACE", env::to_utf8(test.directory / "tick-trace.jsonl")}};
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	bool failed = false;
	try
	{
		// Past what a short string holds in place: every copy of a path or a checksum fails.
		const pbd::test::failing_allocations short_of_memory{32};
		session_runtime::configure_match_replay(engine, session.playback());
		session_runtime::configure_live_recording(engine, session.match(), session.playback(), session.practice());
	}
	catch (const std::bad_alloc&)
	{
		failed = true;
	}
	check(!failed, "preparing a recording ended the match setup");
	const auto& recording = session.playback().match_replay;
	check(recording.requested && recording.setup_error && std::string_view(recording.setup_error) == "replay_memory_unavailable");
	check(!recording.live.enabled() && engine.active.load());
}

PBD_TEST(PbdSessionRecords, TheWriterBorrowsTheCaptureDirectoryAfterSetup)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& directory = session.engine().checkpoint.capture_directory;
	directory = test.directory / std::wstring(100, L'x');
	bool borrowed = false;
	{
		const pbd::test::failing_allocations fail{100};
		const auto writer = session.make_record_writer();
		borrowed = &writer.data.settings.directory == &directory;
	}
	check(borrowed);
}

#ifdef PBD_DIAGNOSTIC_BUILD
PBD_TEST(PbdSessionRecords, TheSavedFighterProbeRequiresAPlatformSave)
{
	lobby_test_state::sample_document test;
	const pbd::test::test_switches settings{{"PBD_SAVED_FIGHTER_PROBE_INDEX", "1"}};
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	session_runtime::diagnostic_hooks::configure_input_options(engine);
#ifdef _WIN32
	check(engine.diagnostic.saved_fighter_index == 1);
#else
	check(!engine.diagnostic.saved_fighter_index);
#endif
}

PBD_TEST_IN(local_fight_fixture, PbdSessionRecords, AFailedSnapshotRangeAllocationLeavesTheFrameAlone)
{
	pbd::test::local_fight_fixture session;
	auto& engine = session.engine();
	engine.checkpoint.capture_directory = session.directory.path;
	engine.session.match_start = 0;
	engine.diagnostic.match_snapshot_ranges.resize(256, {0x1008e000, 0x1008f000});
	engine.rows.inputs.resize(1);
	engine.rows.extend(false);
	auto& row = engine.rows.claim_sample(0);
	session_runtime::tick_dispatch tick{session.make_boundary(), 0, row};
	{
		pbd::test::failing_allocations fail(1024);
		session_runtime::diagnostic_hooks::write_snapshots(tick);
	}
	check(!row.failure && engine.session.pending_end == session_runtime::collecting);
	check(!std::filesystem::exists(session.directory.path / "match-snapshot-1-0.bin"));
}
#endif
