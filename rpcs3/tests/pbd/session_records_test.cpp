#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/replay/pbd_takeover_restore_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_row_records.h"

#include <fstream>
#include <string>
#include <string_view>

using namespace pbd;
using pbd::test::check;
using pbd::test::peer_match_fixture;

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
		check(engine.correction.open_journal(test.directory));
		engine.correction.row_text = "unused";
		session_runtime::update_sample row{};
		row.completed = true;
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
