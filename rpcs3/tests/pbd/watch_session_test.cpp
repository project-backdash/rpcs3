#include "peer_match_fixture.h"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/emulator/match/pbd_spectator_boundary_steps.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/core/session/pbd_environment_names.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/RSX/RSXThread.h"

#include <fstream>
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

// The player closes the watcher's window, alone or after a guard failed, and the emulation is torn down: finalize()
// publishes how the watch ended.
PBD_TEST(PbdWatchSession, AClosedWindowStopsTheWatchAndAnEarlierGuardKeepsItsName)
{
	for (const bool guard_failed_first : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		const restore_volume volume;
		watcher(session, test.directory);
		if (guard_failed_first)
		{
			session.engine().guard_failure.store("emulation_generation_changed");
			session.runtime.finish(session_runtime::guard_failed);
		}
		session_mode::note_window_closed();
		session.runtime = thread_state::aborting;
		session.runtime = thread_state::finished;
		session.runtime = thread_state::destroying_context;
		check(session.finalized());
		const auto report = watch_report(test.directory);
		check(json::is(report.find("type"), guard_failed_first ? "refused" : "stopped"));
		check(json::is(report.find("reason"), guard_failed_first ? "emulation_generation_changed" : "window_closed"));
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
	engine.rows.roll_watch_history(playback.match_replay.requested);
	auto call = session.make_boundary();
	constexpr u32 last = rollback_session::max_updates - 1;
	engine.rows.published.store(last);
	auto& row = engine.rows.claim_sample(last);
	row.completed = true;
	call.complete_live_row(last, row);
	check(engine.active.load() && engine.rows.published.load() == last + 1, "the watch ended where its script does");
	check(!history_retired(engine.rows, engine.written_through, !!engine.trace, match.peer), "unwritten watch rows must remain available to the record writer");
	engine.written_through.store(last + 1); // The fixture has no record thread; acknowledge its completed rows.
	check(!call.reclaim_session_history(last + 1), "a watcher's history could not be reused past its first lap");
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
	tick.combat_read = tick.generator_read = false;
	tick.combat = {1, pbd::confirmed_hash::unread_region, 3};
	const auto facts = session_runtime::sync_facts_at(engine.rows, 7, 3);
	check(facts.verified && facts.combat == tick.combat);
}
