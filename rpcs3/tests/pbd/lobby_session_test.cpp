#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/rollback/pbd_match_observation.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;
using pbd::test::restore_volume;
using pbd::test::round_call_memory;

namespace
{
	// A step of the lobby ended the set, and the callback of its boundary is still the dispatch's to end.
	void check_refused_row(peer_match_fixture& session)
	{
		auto& engine = session.engine();
		check(!session.match().lobby.set->healthy() && engine.reason.load() == session_runtime::guard_failed);
		check(engine.callback.inside(), "the lobby released the row before dispatch finished");
		engine.end_callback();
		check(!engine.callback.inside() && engine.boundary_slot.read().sequence == 1);
	}
} // namespace

PBD_TEST(PbdLobbySession, ARefusedRematchKeepsTheRowUntilDispatchFinishes)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.generation = 7;
	constexpr u32 index = 0;
	auto call = session.make_boundary();
	session_runtime::tick_dispatch dispatch{call, index, engine.rows.claim_sample(index)};
	// The unstarted PPU cannot own a rematch load.
	check(session.match().lobby.rematch.arm_start({{12, 32}, 17}, {3, 2, {100, 100}}, engine.generation, index));
	check(dispatch.advance_native_match());
	check_refused_row(session);
}

PBD_TEST(PbdLobbySession, ARefusedObservationKeepsTheRowUntilDispatchFinishes)
{
	lobby_test_state::sample_document test;
	round_call_memory memory;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.generation = 7;
	constexpr u32 index = 0;
	auto call = session.make_boundary();
	session_runtime::tick_dispatch dispatch{call, index, engine.rows.claim_sample(index)};
	// The set refuses an observation before its first boundary.
	lobby_set::clean_start start{123, engine.generation, std::string(64, 'b'), "NPUB30009", true};
	check(session.match().lobby.set->begin(index + 1, 0x8000007b, std::move(start)));
	check(session_runtime::match_observation{dispatch.this_tick(), session.playback(), session.practice(), {}}.observe_set());
	check_refused_row(session);
}

// A command that only changes what is shown ends no fight: not for content that cannot be used, and not for an
// acknowledgement that cannot be written yet, which is written before anything after it.
PBD_TEST(PbdLobbySession, ADisplayCommandNeverEndsTheFight)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& channel = *match.lobby.channel;
	const auto& identity = channel.identity();
	const auto command = [&](u32 serial, const std::string& fields)
	{
		std::ofstream file(test.directory / ("set-command-" + std::to_string(serial) + ".json"), std::ios::binary);
		file << R"({"schema":")" << set_channel::schema_of(identity) << R"(","sessionId":")" << identity.session_id << R"(","setId":")" << identity.set_id
			 << R"(","serial":)" << serial << ',' << fields << '}';
		check(file.good());
	};
	// A file in an event's place keeps that event from being written.
	const auto block = [&](u32 serial)
	{
		const auto path = test.directory / ("set-event-" + std::to_string(serial) + ".json");
		std::ofstream(path) << "taken";
		return path;
	};
	match.lobby.vs_cards_on = true;
	match.lobby.vs_characters = {"FIGHTER BRAVO", "FIGHTER ALPHA"};
	auto call = session.make_boundary();
	const auto look = [&]
	{
		match.lobby.next_poll = {};
		check(!call.lobby().poll_command() && engine.active.load() && channel.healthy());
	};
	command(1, R"("type":"vs_cards","visible":7)");
	const auto first = block(1);
	look();
	check(channel.last_command() == 0, "a command was passed over");
	std::filesystem::remove(first);
	look();
	check(channel.last_command() == 1 && match.lobby.vs_cards_on && match.lobby.vs_characters[0] == "FIGHTER BRAVO");
	command(2, R"("type":"stream_status","status":"fast")");
	look();
	check(channel.last_command() == 2);
	// The same while a boundary is held for the other PC.
	command(3, R"("type":"vs_cards","visible":false)");
	const auto third = block(3);
	match.lobby.next_poll = {};
	check(!call.lobby().wait_end() && engine.active.load() && channel.healthy() && channel.last_command() == 2);
	std::filesystem::remove(third);
	match.lobby.next_poll = {};
	check(!call.lobby().wait_end() && engine.active.load() && channel.last_command() == 3 && !match.lobby.vs_cards_on);
	// A command of another session is none of this set's, whatever it would show. It is not taken, and the fight goes on.
	std::ofstream(test.directory / "set-command-4.json", std::ios::binary)
		<< R"({"schema":")" << set_channel::schema_of(identity) << R"(","sessionId":"another","setId":")" << identity.set_id
		<< R"(","serial":4,"type":"vs_cards","visible":true})";
	look();
	check(channel.last_command() == 3 && !match.lobby.vs_cards_on);
}

// The next game follows a result. A command for it that is here before the result waits for it, and the fight goes on.
PBD_TEST(PbdLobbySession, AnEarlyContinuationWaitsForTheResult)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	match.lobby.set.reset();
	match.lobby.channel = std::make_unique<set_channel::channel>(test.directory, lobby_test_state::identity(2, true));
	match.lobby.set = std::make_unique<lobby_set::driver>(*match.lobby.channel,
		[](const std::vector<std::uint8_t>&)
		{
			return std::string(64, 'a');
		});
	auto& channel = *match.lobby.channel;
	const auto& identity = channel.identity();
	{
		std::ofstream file(test.directory / "set-command-1.json", std::ios::binary);
		file << R"({"schema":")" << set_channel::schema_of(identity) << R"(","sessionId":")" << identity.session_id << R"(","setId":")" << identity.set_id
			 << R"(","serial":1,"type":"continue_game","gameNumber":)" << identity.game_number + 1 << R"(,"score":{"left":)" << identity.games.left + 1
			 << R"(,"right":)" << identity.games.right << "}}";
		check(file.good());
	}
	// The files are read on their own thread.
	const auto until = session_clock::now() + std::chrono::seconds(2);
	bool read = false;
	while (!(read = channel.next_command(identity.game_number).value.has_value()) && session_clock::now() < until)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	check(read, "the command itself is a good one");
	auto call = session.make_boundary();
	for (int look = 0; look < 2; ++look)
	{
		match.lobby.next_poll = {};
		check(!call.lobby().poll_command() && engine.active.load() && channel.healthy());
	}
	check(channel.last_command() == 0 && channel.next_command(identity.game_number).value.has_value(), "the command waits in its place");
}

// The lobby says that the next game started, and the boundary publishes the rows since the last game's end for it.
PBD_TEST(PbdLobbySession, AStartedContinuationLeavesItsRowsToTheBoundary)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	match.lobby.set.reset();
	match.lobby.channel = std::make_unique<set_channel::channel>(test.directory, lobby_test_state::identity(2, true));
	match.lobby.set = std::make_unique<lobby_set::driver>(*match.lobby.channel,
		[](const std::vector<std::uint8_t>&)
		{
			return std::string(64, 'a');
		});
	check(match.lobby.set->begin(0, 0x8000007b, {123, engine.generation, std::string(64, 'b'), "NPUB30009", true}));
	lobby_test_state::win_game(*match.lobby.set);
	// The game ended at boundary 11, which ran before the command arrived.
	engine.rows.inputs.resize(16);
	engine.rows.extend(false);
	engine.next_index = 12;
	auto& row = engine.rows.claim_sample(11);
	row.entry_seen = row.completed = true;
	for (auto& port : row.ports)
		port.injected = port.posted = true;
	auto& tick = engine.rows.claim_tick(11);
	tick.read = tick.combat_read = tick.generator_read = true;
	tick.scene[0] = supported_game::scene::resource_load;
	tick.frame_counter = 0x80000086;
	{
		std::ofstream file(test.directory / "set-command-1.json", std::ios::binary);
		file
			<< R"({"schema":"pbd-set-contract-2","serial":1,"sessionId":"session-test","setId":"set-test","type":"continue_game","gameNumber":2,"score":{"left":1,"right":0}})";
		check(file.good());
	}
	auto call = session.make_boundary();
	const auto until = session_clock::now() + std::chrono::seconds(2);
	bool started = false;
	while (!started && engine.active.load() && session_clock::now() < until)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		started = call.lobby().poll_command();
	}
	check(started && engine.active.load() && match.lobby.channel->identity().game_number == 2);
	check(!match.lobby.set->complete() && !match.lobby.set->sealed_game() && engine.rows.published.load() == 0);
	call.confirmed().publish_through(engine.next_index);
	check(engine.active.load() && match.lobby.set->healthy() && engine.rows.published.load() == 12);
	// Nothing more starts until the next command.
	match.lobby.next_poll = {};
	check(!call.lobby().poll_command() && engine.active.load());
}

// Exercise the publication and audio consumers around the actual VS screen.
PBD_TEST(PbdLobbySession, LoadingCoverAndMuteEndAtTheVsFrame)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	restore_volume volume;
	auto& engine = session.engine();
	auto& match = session.match();
	engine.generation = 7;
	check(match.lobby.rematch.arm_start({{12, 32}, 17}, {3, 2, {100, 100}}, engine.generation, 0));
	auto call = session.make_boundary();
	call.lobby().publish_game_overlay();
	call.lobby().selection_audio();
	check(game_overlay::load().selection_transition && match.lobby.selection_audio_muted && engine.game_overlay.audio_muted);

	for (const u32 scene : {8u, 9u})
	{
		call.lobby().publish_set_notices(scene);
		call.lobby().selection_audio();
		check(!match.lobby.vs_seen && game_overlay::load().selection_transition);
		check(match.lobby.selection_audio_muted && engine.game_overlay.audio_muted && g_cfg.audio.volume.get() == 0);
	}
	for (const u32 scene : {10u, 11u, 12u})
	{
		call.lobby().publish_set_notices(scene);
		call.lobby().selection_audio();
		check(match.lobby.vs_seen && !game_overlay::load().selection_transition);
		check(!match.lobby.selection_audio_muted && !engine.game_overlay.audio_muted);
	}
}

// A menu open when the set starts delays the in-game selection until it is closed, and is no reason to end the set.
PBD_TEST(PbdLobbySession, AnOpenMenuDelaysTheSelection)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto call = session.make_boundary();
	session.engine().game_overlay.panel.visible = true;
	check(call.lobby().selection_waits_for_menu() && session.match().lobby.set->healthy());
	session.engine().game_overlay.panel.visible = false;
	check(!call.lobby().selection_waits_for_menu());
}

// A command that cannot be read ends no fight, neither while the game runs nor while it waits for the other PC.
PBD_TEST(PbdLobbySession, AnUnreadableCommandNeverEndsTheFight)
{
	lobby_test_state::sample_document test;
	{
		std::ofstream file(test.directory / "set-command-1.json", std::ios::binary);
		file << "not a command";
		check(file.good());
	}
	peer_match_fixture session(test.directory);
	auto timeout = session.deadline();
	auto& engine = session.engine();
	auto& match = session.match();
	auto call = session.make_boundary();
	check(!call.lobby().poll_command());
	match.lobby.next_poll = {};
	check(!call.lobby().wait_end());
	check(engine.active.load() && match.lobby.set->healthy() && match.lobby.channel->last_command() == 0);
}
