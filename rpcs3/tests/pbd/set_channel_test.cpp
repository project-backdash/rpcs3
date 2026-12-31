#include "pbd_test.h"
#include "failing_allocations.h"
#include "pbd_test_directory.h"
#include "set_channel_fixture.h"
#include "test_switches.h"

#include "Emu/PBD/core/match/pbd_set_channel.h"
#include "Emu/PBD/core/match/pbd_set_event_payload.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"
#include "Emu/PBD/core/util/pbd_file_host.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <regex>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

using pbd::test::check;
using namespace set_fixture;

namespace
{
	bool valid_event_payload(std::string_view type, const pbd::json::json_value& value, const pbd::set_channel::manifest& expected)
	{
		return pbd::set_channel::event_payload_reader{value, expected}.valid(type);
	}
} // namespace

PBD_TEST(PbdSetChannel, AnOversizeCosmeticFieldDoesNotRefuseTheSet)
{
	using namespace pbd::set_channel;
	auto parsed = json_parser(sample_document).parse();
	check(parsed.value);
	for (auto& [name, player] : parsed.value->fields)
		if (name == "left")
			player.fields.emplace_back("lookTable", json_value::string(std::string(40000, 'A')));
	const auto set = parse_manifest(serialize(*parsed.value), supported);
	check(set.value && set.value->left.custom_fields);
	check(!set.value->left.look && set.value->left.look_table.empty());
}

PBD_TEST(PbdSetChannel, APublishedSetRetriesOnlyDeniedReadsBeforeItBinds)
{
	using namespace std::chrono_literals;
	using namespace pbd::set_channel;
	for (const std::string_view outcome : {"recover", "denied", "cancel", "malformed", "missing"})
	{
		std::chrono::steady_clock::time_point now{};
		unsigned reads = 0;
		const auto result = pbd::launcher_files::read_published([&]() -> pbd::json::result<manifest>
			{
				++reads;
				if (outcome == "malformed")
					return parse_manifest("{", supported);
				if (outcome == "missing")
					return {{}, "unavailable"};
				if (reads == 1 || outcome != "recover")
					return {{}, "read_failed"};
				return parse_manifest(sample_document, supported);
			},
			[&]
			{
				now += 250ms;
				return outcome != "cancel";
			},
			[&]
			{
				return now;
			});
		check(result.value.has_value() == (outcome == "recover"));
		const unsigned expected = outcome == "recover" ? 2u : 1u;
		check(reads == (outcome == "denied" ? 5u : expected));
		if (outcome == "malformed" || outcome == "missing")
			check(now == std::chrono::steady_clock::time_point{});
	}
}

PBD_TEST(PbdSetChannel, ResourcePressureRetriesOnlyTheUnstartedThread)
{
	using namespace std::chrono_literals;
	for (const unsigned delayed : {0u, 1u})
	{
		std::chrono::steady_clock::time_point now{};
		std::array<unsigned, 2> attempts{}, runs{};
		std::array<std::thread, 2> workers;
		for (unsigned i = 0; i < workers.size(); ++i)
			workers[i] = pbd::launcher_files::start_workers([&, i]
				{
					if (++attempts[i] == 1 && i == delayed)
						throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
					return std::thread([&, i]
						{
							++runs[i];
						});
				},
				[&]
				{
					now += 25ms;
					return true;
				},
				[&]
				{
					return now;
				});
		for (auto& worker : workers)
			worker.join();
		check(attempts[delayed] == 2 && attempts[1 - delayed] == 1);
		check(runs[0] == 1 && runs[1] == 1 && now.time_since_epoch() == 25ms);
	}
	unsigned attempts = 0;
	try
	{
		pbd::launcher_files::start_workers([&]() -> std::thread
			{
				++attempts;
				throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
			},
			[]
			{
				return false;
			},
			[]
			{
				return std::chrono::steady_clock::time_point{};
			});
		check(false);
	}
	catch (const std::system_error& error)
	{
		check(attempts == 1 && error.code() == std::errc::resource_unavailable_try_again);
	}
}

PBD_TEST(PbdSetChannel, AFailedWorkerStartKeepsTheAdmittedSetAndFirstSerial)
{
	using namespace std::chrono_literals;
	using namespace pbd::set_channel;
	const auto admitted = parse_manifest(sample_document, supported);
	check(admitted.value);
	for (const std::string_view fault : {"writer", "reader", "persistent", "other"})
	{
		const pbd::test::temporary_directory scratch;
		std::chrono::steady_clock::time_point now{};
		unsigned attempts = 0;
		try
		{
			auto output = pbd::launcher_files::start_workers([&]
				{
					if (++attempts == 1 || fault == "persistent")
					{
						if (fault == "other")
							throw std::system_error(std::make_error_code(std::errc::invalid_argument));
						// A reader launch unwinds the writer that has already started.
						std::optional<pbd::numbered_files::outgoing_series> writer;
						if (fault == "reader")
							writer.emplace(pbd::numbered_files::series{scratch.path, "set-event"}, true);
						throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
					}
					return std::make_unique<channel>(scratch.path, *admitted.value, true);
				},
				[&]
				{
					now += 500ms;
					return true;
				},
				[&]
				{
					return now;
				});
			check((fault == "reader" || fault == "writer") && attempts == 2);
			check(output->identity().session_id == admitted.value->session_id);
			check(output->write_event("game_started", picks()) && output->flush());
			check(output->last_event() == 1 && read_text(scratch.path / "set-event-1.json").value);
		}
		catch (const std::system_error& error)
		{
			check((fault == "persistent" && attempts == 3 && error.code() == std::errc::resource_unavailable_try_again) ||
				  (fault == "other" && attempts == 1 && error.code() == std::errc::invalid_argument));
		}
	}
}

PBD_TEST(PbdSetChannel, BackgroundChannelDrainsExactEnvelopesAndRefusesACollision)
{
	using namespace pbd::set_channel;
	const auto admitted = parse_manifest(sample_document, supported);
	check(admitted.value);
	const pbd::test::temporary_directory scratch;
	const auto& directory = scratch.path;
	{
		channel output(directory, *admitted.value, true);
		check(output.write_event("game_started", picks()));
		{
			std::ofstream file(directory / "pending-command.tmp", std::ios::binary);
			file << envelope("\"type\":\"stream_status\",\"status\":\"active\"");
		}
		std::filesystem::rename(directory / "pending-command.tmp", directory / "set-command-1.json");
		result<command> command;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		do
		{
			command = output.next_command(1);
			if (command.value || command.error != "unavailable")
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		} while (std::chrono::steady_clock::now() < deadline);
		check(output.last_command() == 0 && command.value && output.next_command(1).value);
		check(command.value && output.acknowledge(*command.value));
		check(!output.acknowledge(*command.value) && !output.next_command(1).value);
		check(output.flush() && output.last_event() == 2 && output.last_command() == 1);
		const auto first = read_text(directory / "set-event-1.json");
		const auto second = read_text(directory / "set-event-2.json");
		check(first.value && second.value);
		const auto start = json_parser(*first.value).parse();
		const auto ack = json_parser(*second.value).parse();
		check(start.value && is(start.value->find("type"), "game_started"));
		check(ack.value && is(ack.value->find("type"), "command_applied"));
		check(start.value->find("serial")->text == "1" && ack.value->find("serial")->text == "2");
	}
	{
		channel collision(directory, *admitted.value, true);
		check(collision.write_event("game_started", picks()));
		check(!collision.flush() && collision.healthy() && collision.retrying());
		const auto second = read_text(directory / "set-event-2.json");
		check(second.value && second.value->find("command_applied") != std::string::npos);
		check(collision.last_event() == 1);
	}
}

// An event the folder refuses for a moment is written later, in its order, and the channel stays usable meanwhile.
PBD_TEST(PbdSetChannel, AnEventThatCannotBeWrittenYetWaitsAndTheChannelStaysUsable)
{
	using namespace pbd::set_channel;
	const pbd::test::temporary_directory temporary;
	const auto& directory = temporary.path;
	std::filesystem::create_directory(directory / "set-event-1.json");
	const auto admitted = parse_manifest(sample_document, supported);
	check(admitted.value);
	channel output(directory, *admitted.value, true);
	check(output.write_event("game_started", picks()));
	check(output.healthy() && !output.output_failed() && output.write_event("game_started", picks()));
	check(std::filesystem::is_directory(directory / "set-event-1.json") && !std::filesystem::exists(directory / "set-event-2.json"));
	check(std::filesystem::remove(directory / "set-event-1.json"));
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!std::filesystem::exists(directory / "set-event-2.json") && std::chrono::steady_clock::now() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	check(std::filesystem::is_regular_file(directory / "set-event-1.json") && std::filesystem::exists(directory / "set-event-2.json") && output.healthy());
}

PBD_TEST(PbdSetChannel, AGameStartCarriesTheNativeCapsuleStringBudget)
{
	using namespace pbd::set_channel;
	const auto admitted = parse_manifest(sample_document, supported);
	check(admitted.value);
	const pbd::test::temporary_directory scratch;
	const auto& directory = scratch.path;
	const std::string native_hex(9024, 'a');
	{
		channel output(directory, *admitted.value);
		auto payload = picks();
		payload.fields.emplace_back("gameStartCapsule", json_value::object({{"nativeResourceState", json_value::string(native_hex)}}));
		check(output.write_event("game_started", payload) && output.healthy());
		const auto text = read_text(directory / "set-event-1.json");
		check(text.value && !json_parser(*text.value).parse().value);
		const auto parsed = json_parser(*text.value, max_json_nodes * 4, max_file_bytes, 65536).parse();
		check(parsed.value && parsed.value->find("gameStartCapsule")->find("nativeResourceState")->text == native_hex);
	}
	{
		channel output(directory, *admitted.value);
		auto payload = picks();
		payload.fields.emplace_back("unrelated", json_value::string(native_hex));
		check(!output.write_event("game_started", payload) && output.error() == "invalid_event_payload");
	}
}

PBD_TEST(PbdSetChannel, AGameTakesOnlyASetItCanPlay)
{
	const auto fixed = fixed_session(), selected = selected_session(); // the left player's and the right player's
	const auto code = [](const manifest& set, const set_start& game) -> std::string_view
	{
		const auto refused = refuse_start(set, game);
		return refused ? refused->code : "";
	};
	const set_start left{true, 0, true, true}, right{true, 1, true, false};
	check(code(fixed, left).empty() && code(selected, right).empty());
	// A warm game takes the way of picking from the set.
	check(code(fixed, {true, 0, true, {}}).empty() && code(selected, {true, 1, true, {}}).empty());
	check(code(fixed, {true, 0, true, false}) == "lobby_preselect_required");
	check(code(selected, {true, 1, true, true}) == "lobby_preselect_conflict");
	// The first reason is given when several hold.
	check(code(fixed, {true, 0, false, false}) == "emulator_build_mismatch");
	check(std::string_view(refuse_start(fixed, {true, 0, false, true})->stop) == "lobby_emulator_build_mismatch");
	check(code(fixed, {false, 0, false, false}) == "lobby_session_unverified");
	check(code(fixed, right) == "lobby_session_unverified" && code(selected, left) == "lobby_session_unverified");
}

PBD_TEST(PbdSetChannel, AFixedSetsRulesAreExact)
{
	const auto session = fixed_session();
	check(session.contract == 1 && session.selection.mode == selection_mode::fixed && schema_of(session) == "pbd-set-contract-1");
	check(session.local_side == side::left && session.left.row == 12 && session.right.row == 32);
	check(session.stage_id == 17 && session.first_to_games == 2 && session.rounds_per_game == 3);
	check(!session.allow_jinpachi);
	const auto allowed = parse_manifest(changed(sample_document, "\"roundsPerGame\":3", "\"roundsPerGame\":3,\"allowJinpachi\":true"), supported);
	check(allowed.value && allowed.value->allow_jinpachi);
	for (const auto row : {81u, 82u, 83u, 84u})
	{
		const auto jinpachi = changed(sample_document, "\"row\":12", "\"row\":" + std::to_string(row));
		check(!parse_manifest(jinpachi, supported).value);
		check(parse_manifest(changed(jinpachi, "\"roundsPerGame\":3", "\"roundsPerGame\":3,\"allowJinpachi\":true"), supported).value);
	}
	for (const auto invalid : {"null", "1", "\"true\""})
		check(
			!parse_manifest(changed(sample_document, "\"roundsPerGame\":3", std::string("\"roundsPerGame\":3,\"allowJinpachi\":") + invalid), supported).value,
			invalid);
	check(parse_manifest(changed(sample_document, "\"schema\":", "\"future\":[true,null,{\"ratio\":1.25e2}],\"schema\":"), supported).value);
	check(!parse_manifest(changed(sample_document, "\"localSide\":\"left\"", "\"localSide\":\"wrong\""), supported).value);
	check(!parse_manifest(changed(sample_document, "\"row\":12", "\"row\":85"), supported).value, "a row the character table does not have");
	check(parse_manifest(changed(sample_document, "\"id\":17", "\"id\":37"), supported).value);
	check(!parse_manifest(changed(sample_document, "\"id\":17", "\"id\":38"), supported).value, "a stage the game does not have");
	check(!parse_manifest(changed(sample_document, "\"roundsPerGame\":3", "\"roundsPerGame\":2"), supported).value);
	check(!parse_manifest(changed(sample_document, "\"firstToGames\":2", "\"firstToGames\":11"), supported).value);
	check(!parse_manifest(changed(sample_document, "\"localMemberId\":\"left-member\"", "\"localMemberId\":\"right-member\""), supported).value);
	check(!parse_manifest(changed(sample_document, "\"gameNumber\":1", "\"gameNumber\":2"), supported).value);
	check(!parse_manifest(changed(sample_document, "\"compat\":\"fingerprint\"", "\"compat\":\"other\""), supported).value);
	check(!parse_manifest(changed(sample_document, "\"name\":\"Left\"", "\"name\":\"Left\\n\""), supported).value);
	check(!parse_manifest(changed(sample_document, "\"row\":12", "\"row\":12,\"row\":32"), supported).value);
	check(!parse_manifest(sample_document + "{}", supported).value);
	check(!parse_manifest(std::string(max_file_bytes + 1, ' '), supported).value);
}

PBD_TEST(PbdSetChannel, NumbersTextAndNestingFollowTheJsonRules)
{
	check(!json_parser("{\"x\":01}").parse().value);
	check(!json_parser("{\"x\":1.,\"y\":2}").parse().value);
	check(!json_parser("{\"x\":1e}").parse().value);
	check(!json_parser("{\"x\":NaN}").parse().value);
	check(!json_parser("{\"x\":\"\\uD800\"}").parse().value);
	check(!json_parser("{\"x\":\"\\uDC00\"}").parse().value);
	const auto unicode = json_parser("{\"x\":\"\\uD83D\\uDE00\"}").parse();
	check(unicode.value && unicode.value->find("x")->text.size() == 4);
	std::string nested(18, '[');
	nested += "null";
	nested += std::string(18, ']');
	check(!json_parser(nested).parse().value);
}

PBD_TEST(PbdSetChannel, TheNextGameFollowsTheSetsNumberAndScore)
{
	const auto session = fixed_session();
	check(parse_command(next_fixed_game, session, 1, 1).value);
	check(!parse_command(next_fixed_game, session, 2, 1).value);
	check(!parse_command(changed(next_fixed_game, "\"gameNumber\":2", "\"gameNumber\":3"), session, 1, 1).value);
	check(!parse_command(changed(next_fixed_game, "\"left\":1", "\"left\":2"), session, 1, 1).value);
	check(!parse_command(envelope(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"stage":{"rule":"fixed","id":23})"), session, 1, 1)
			.value);
	check(!parse_command(
		envelope(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"rules":{"firstToGames":3,"roundsPerGame":3})"), session, 1, 1)
			.value);
	// A drawn game's replay keeps its number and score, and only the explicit marker allows that.
	const auto replay = envelope(R"("type":"continue_game","gameNumber":1,"score":{"left":0,"right":0},"replay":"draw")");
	const auto replayed = parse_command(replay, session, 1, 1);
	check(replayed.value && replayed.value->replay && replayed.value->game_number == 1);
	check(!parse_command(changed(replay, "\"replay\":\"draw\"", "\"replay\":\"other\""), session, 1, 1).value);
	check(!parse_command(changed(replay, "\"replay\":\"draw\"", "\"replay\":true"), session, 1, 1).value);
	check(!parse_command(envelope(R"("type":"continue_game","gameNumber":1,"score":{"left":0,"right":0})"), session, 1, 1).value);
	check(!parse_command(envelope(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"replay":"draw")"), session, 1, 1).value);
	check(parse_command(next_fixed_game, session, 1, 1).value && !parse_command(next_fixed_game, session, 1, 1).value->replay);
	auto later = session;
	later.game_number = 2;
	later.games = {1, 0};
	const auto replay_two = envelope(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"replay":"draw")");
	check(parse_command(replay_two, later, 1, 2).value);
	check(!parse_command(changed(replay_two, "\"left\":1,\"right\":0", "\"left\":0,\"right\":1"), later, 1, 2).value);
}

PBD_TEST(PbdSetChannel, OnlyTheKnownCommandsApply)
{
	const auto session = fixed_session();
	check(parse_command(
		envelope(
			R"("type":"show_post_set","role":"loser","allowedActions":["rematch_same","random_other","change_fighter","leave_seat"],"challengerWaiting":false)"),
		session, 1, 1)
			.value);
	check(
		!parse_command(envelope(R"("type":"show_post_set","role":"winner","allowedActions":["random_other"],"challengerWaiting":false)"), session, 1, 1).value);
	check(parse_command(envelope(R"("type":"choice_rejected","reason":"fighter_not_in_reviewed_roster")"), session, 1, 1).value);
	check(parse_command(envelope(R"("type":"end_set","reason":"service_lost")"), session, 1, 1).value);
	check(!parse_command(envelope(R"("type":"end_set","reason":"invented_winner")"), session, 1, 1).value);
	check(parse_command(envelope(R"("type":"stream_status","status":"paused_slow")"), session, 1, 1).value);
	check(!parse_command(envelope(R"("type":"erase_memory")"), session, 1, 1).value);
	check(std::regex_match(pbd::file_host::utc_now(), std::regex("[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\\.[0-9]{3}Z")));
}

PBD_TEST(PbdSetChannel, AChatMessageThatCannotBeShownIsLeftOut)
{
	const auto session = fixed_session();
	check(parse_command(
		envelope(R"("type":"chat_overlay","visible":true,"additions":[{"messageId":"chat-1","at":"2026-10-01T00:00:00Z","authorName":"Left","text":"GGs"}])"),
		session, 1, 1)
			.value);
	// A message that cannot be shown is left out and named; the others stay.
	const auto chat = parse_command(
		envelope(
			R"("type":"chat_overlay","visible":true,"additions":[{"messageId":"a","at":"now","text":"one\u0007"},{"messageId":"b","authorName":"seventeen letters","text":"two"},{"messageId":"c","authorName":7,"text":"three"},{"messageId":"d","authorName":"","text":"four"},{"messageId":"e","authorName":"Left","text":null}])"),
		session, 1, 1);
	check(chat.value && chat.value->additions.size() == 2);
	check(chat.value->additions[0].id == "d" && chat.value->additions[0].author.empty() && chat.value->additions[0].text == "four");
	check(chat.value->additions[1].id == "e" && chat.value->additions[1].author == "Left" && chat.value->additions[1].text.empty());
	check(chat.value->ignored == std::vector<std::string>{"chat_overlay.additions"});
}

// The cards draw a caption of each side and nothing else of it, so nothing else of it is asked for.
PBD_TEST(PbdSetChannel, VsCardsAskOnlyForWhatTheyShow)
{
	const auto session = fixed_session();
	const auto read = [&](const std::string& fields)
	{
		return parse_command(envelope(R"("type":"vs_cards",)" + fields), session, 1, 1);
	};
	const auto cards = read(R"("visible":true,"left":{"language":"EN","region":"N. America"},"right":{"language":"","region":"Europe"})");
	check(cards.value && cards.value->kind == command_kind::vs_cards && cards.value->visible && cards.value->unusable.empty());
	for (const auto fields : {R"("visible":false)", R"("visible":true,"left":{"language":"EN"})", R"("visible":true,"left":7,"right":{"region":1})"})
	{
		const auto sparse = read(fields);
		check(sparse.value && sparse.value->unusable.empty(), fields);
	}
	// Without its visibility the command says nothing that can be used.
	const auto unusable = read(R"("left":{"character":"FIGHTER BRAVO"})");
	check(unusable.value && unusable.value->unusable == "bad_vs_cards" && unusable.value->characters[0].empty());
	const auto stream = parse_command(envelope(R"("type":"stream_status","status":"fast")"), session, 1, 1);
	check(stream.value && stream.value->unusable == "bad_stream_status" && stream.value->status.empty());
	// The same content for another set, or under another number, is no command of this one.
	check(parse_command(envelope(R"("type":"vs_cards")"), session, 2, 1).error == "bad_command_envelope");
}

PBD_TEST(PbdSetChannel, PadDataIsOneRecordForEachUpdate)
{
	const auto pad = [](std::string text)
	{
		const auto value = json_value::string(std::move(text));
		return pad_data(&value, 1);
	};
	check(pad("NBIAAAAAAAA") && !pad("NBIAAAAAAAB") && !pad("NBIAAAAAAA") && !pad("NBIAAAAAAAAA") && !pad("NBIAAAAAAA+"));
}

PBD_TEST(PbdSetChannel, LeaveNamesItsCauseAndADrawHasNoWinner)
{
	const auto session = fixed_session();
	const auto neutral_pad = json_value::string("AAAAAAAAAAA");
	check(pad_data(&neutral_pad, 1));
	const auto leave = [](std::string_view cause)
	{
		auto payload = json_value::object({{"action", json_value::string("leave_seat")}});
		if (!cause.empty())
			payload.fields.emplace_back("cause", json_value::string(std::string(cause)));
		return payload;
	};
	for (const std::string_view cause : {"", "start_select", "stop_request", "window_closed"})
		check(valid_event_payload("leave", leave(cause), session), cause);
	check(!valid_event_payload("leave", leave("peer_lost"), session));
	// The waiting box's Leave: no result, and no cause.
	{
		auto waited = json_value::object({{"action", json_value::string("peer_wait")}});
		check(valid_event_payload("leave", waited, session));
		waited.fields.emplace_back("cause", json_value::string("start_select"));
		check(!valid_event_payload("leave", waited, session));
	}
	const auto drawn = [](std::uint32_t left, std::uint32_t right, json_value named, std::string_view outcome)
	{
		auto payload = picks();
		payload.fields.emplace_back("winner", std::move(named));
		payload.fields.emplace_back("outcome", json_value::string(std::string(outcome)));
		payload.fields.emplace_back("roundWins", json_value::object({{"left", json_value::number(left)}, {"right", json_value::number(right)}}));
		return payload;
	};
	check(valid_event_payload("game_result", drawn(3, 3, json_value{}, "draw"), session));
	check(!valid_event_payload("game_result", drawn(3, 2, json_value{}, "draw"), session));
	check(!valid_event_payload("game_result", drawn(3, 3, json_value::string("left"), "draw"), session));
	check(!valid_event_payload("game_result", drawn(3, 3, json_value{}, "win"), session));
}

PBD_TEST(PbdSetChannel, ASelectedSetHasNoCharactersYet)
{
	const auto chosen = selected_session();
	check(chosen.contract == 2 && in_game(chosen) && schema_of(chosen) == "pbd-set-contract-2");
	check(chosen.selection.character_seconds == 30 && chosen.selection.stage_seconds == 15);
	check(chosen.left.character_id.empty() && chosen.right.character_id.empty() && chosen.local_side == side::right);
	// A left-out character means the same as null.
	check(parse_manifest(changed(in_game_manifest_text, "\"name\":\"Left\",\"character\":null", "\"name\":\"Left\""), supported).value);
	// A fixed character, a fixed stage, another picker or a stage id cannot be honoured by the stock select.
	check(parse_manifest(changed(in_game_manifest_text, "\"character\":null", "\"character\":{\"id\":\"nina_williams\",\"row\":12}"), supported).error ==
		  "bad_fighters");
	check(parse_manifest(changed(in_game_manifest_text, "{\"rule\":\"in_game\",\"picker\":\"right\"}", "{\"rule\":\"fixed\",\"id\":17}"), supported).error ==
		  "bad_stage");
	check(parse_manifest(changed(in_game_manifest_text, "\"picker\":\"right\"", "\"picker\":\"left\""), supported).error == "bad_stage");
	check(parse_manifest(changed(in_game_manifest_text, "\"picker\":\"right\"", "\"picker\":\"right\",\"id\":17"), supported).error == "bad_stage");
	// The selection is required in contract 2, with a known mode and bounded countdowns.
	check(parse_manifest(changed(in_game_manifest_text, ",\"selection\":{\"mode\":\"in_game\",\"characterSeconds\":30,\"stageSeconds\":15}", ""), supported)
			  .error == "bad_selection");
	check(parse_manifest(changed(in_game_manifest_text, "\"mode\":\"in_game\"", "\"mode\":\"draft\""), supported).error == "bad_selection");
	check(parse_manifest(changed(in_game_manifest_text, "\"characterSeconds\":30", "\"characterSeconds\":0"), supported).error == "bad_selection");
	check(parse_manifest(changed(in_game_manifest_text, "\"stageSeconds\":15", "\"stageSeconds\":100"), supported).error == "bad_selection");
	check(parse_manifest(changed(in_game_manifest_text, "\"stageSeconds\":15", "\"stageSeconds\":\"15\""), supported).error == "bad_selection");
	// Contract 2 can still carry a fixed set (the automatic pre-selection); it then needs fighters and a fixed stage.
	const auto fixed_two = parse_manifest(changed(changed(sample_document, "pbd-set-contract-1", "pbd-set-contract-2"),
											  "\"spectator\":", "\"selection\":{\"mode\":\"fixed\"},\"spectator\":"),
		supported);
	check(
		fixed_two.value && fixed_two.value->contract == 2 && !in_game(*fixed_two.value) && fixed_two.value->left.row == 12 && fixed_two.value->stage_id == 17);
	check(!parse_manifest(changed(changed(in_game_manifest_text, "\"mode\":\"in_game\",\"characterSeconds\":30,\"stageSeconds\":15", "\"mode\":\"fixed\""),
							  "\"character\":null", "\"character\":{\"id\":\"nina_williams\",\"row\":12}"),
		supported)
			.value);
	// An unknown contract refuses: the launcher sees lobby_manifest_invalid at start instead of a set that waits forever.
	check(parse_manifest(changed(in_game_manifest_text, "pbd-set-contract-2", "pbd-set-contract-3"), supported).error == "bad_schema");
	check(parse_manifest(changed(sample_document, "\"schema\":\"pbd-set-contract-1\",", ""), supported).error == "bad_schema");
}

PBD_TEST(PbdSetChannel, AFastRematchNamesItsWholeLoad)
{
	const auto session = fixed_session();
	const auto chosen = selected_session();
	{
		const pbd::rematch::load load{1, 2, 25, 1, {{12, 32}, 23}, {}, true};
		const auto encoded = serialize(pbd::rematch::load_json(load));
		const std::string base = R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1},"load":)";
		const auto text = envelope_in_game(base + encoded);
		const auto parsed = parse_command(text, chosen, 1, 1);
		check(parsed.value && parsed.value->rematch == load && !parsed.value->random_stage);
		check(!parse_command(envelope_in_game(base + encoded + R"(,"stage":"random")"), chosen, 1, 1).value);
		check(!parse_command(changed(text, "\"previousGame\":1", "\"previousGame\":2"), chosen, 1, 1).value);
		check(!parse_command(changed(text, "\"nextGame\":2", "\"nextGame\":3"), chosen, 1, 1).value);
		check(!parse_command(changed(text, "\"epoch\":1", "\"epoch\":1.0"), chosen, 1, 1).value);
		check(!parse_command(changed(text, "\"randomStage\":true", "\"seed\":7,\"randomStage\":true"), chosen, 1, 1).value);
	}
	{
		// Change character: the loser's side picks again in an in-game set's own select. A fixed set has no select to pick in, a
		// drawn game's replay has no loser, and the stage stays, so none of them carries a repick.
		pbd::rematch::load load{1, 2, 25, 1, {{12, 32}, 23}, {}, false};
		load.repick = 1;
		const auto encoded = serialize(pbd::rematch::load_json(load));
		const auto parsed =
			parse_command(envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"load":)" + encoded), chosen, 1, 1);
		check(parsed.value && parsed.value->rematch == load && parsed.value->rematch->repick == 1u && !parsed.value->random_stage);
		const auto fixed = parse_command(envelope(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"load":)" + encoded), session, 1, 1);
		check(fixed.error == "bad_rematch_load");
		auto kept = load;
		kept.repick.reset();
		check(parse_command(
			envelope(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"load":)" + serialize(pbd::rematch::load_json(kept))), session, 1, 1)
				.value);
		auto again = load;
		again.next_game = 1;
		const auto replay_repick =
			parse_command(envelope_in_game(R"("type":"continue_game","gameNumber":1,"score":{"left":0,"right":0},"replay":"draw","load":)" +
										   serialize(pbd::rematch::load_json(again))),
				chosen, 1, 1);
		check(replay_repick.error == "bad_rematch_load");
		again.repick.reset();
		check(parse_command(envelope_in_game(R"("type":"continue_game","gameNumber":1,"score":{"left":0,"right":0},"replay":"draw","load":)" +
											 serialize(pbd::rematch::load_json(again))),
			chosen, 1, 1)
				.value);
		const auto text = envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"load":)" + encoded);
		check(parse_command(changed(text, "\"randomStage\":false", "\"randomStage\":true"), chosen, 1, 1).error == "bad_rematch_load");
		check(parse_command(changed(text, "\"repick\":\"right\"", "\"repick\":\"loser\""), chosen, 1, 1).error == "bad_rematch_load");
		check(!parse_command(
			envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"stage":"random","load":)" + encoded), chosen, 1, 1)
				.value);
	}
}

PBD_TEST(PbdSetChannel, ASelectedSetsCommandsKeepItsSelection)
{
	const auto session = fixed_session();
	const auto chosen = selected_session();
	// Commands of an in-game set carry its schema, and repeated set values may only repeat the in-game rule.
	check(parse_command(next_selected_game, chosen, 1, 1).value);
	check(parse_command(next_fixed_game, chosen, 1, 1).error == "bad_command_envelope");
	check(parse_command(next_selected_game, session, 1, 1).error == "bad_command_envelope");
	check(parse_command(
		envelope_in_game(
			R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1},"stage":{"rule":"in_game","picker":"right"},"right":{"memberId":"right-member","character":null})"),
		chosen, 1, 1)
			.value);
	check(
		parse_command(envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1},"stage":{"rule":"fixed","id":17})"), chosen, 1, 1)
			.error == "changed_set_values");
	check(
		parse_command(
			envelope_in_game(
				R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1},"left":{"memberId":"left-member","character":{"id":"nina_williams","row":12}})"),
			chosen, 1, 1)
			.error == "changed_set_values");
	check(parse_command(envelope_in_game(R"("type":"continue_game","gameNumber":1,"score":{"left":0,"right":0},"replay":"draw")"), chosen, 1, 1).value);
	// Rematch with random stage: "stage":"random" marks an in-game set's next_fixed_game game, whose stage countdown starts at zero. A drawn
	// game's replay has no loser to ask for it, a fixed set has no roulette to stop, and no other string is a stage.
	{
		const auto random =
			parse_command(envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1},"stage":"random")"), chosen, 1, 1);
		check(random.value && random.value->random_stage && !random.value->replay && random.value->game_number == 2);
		check(!parse_command(next_selected_game, chosen, 1, 1).value->random_stage);
		check(!parse_command(
			envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1},"stage":{"rule":"in_game","picker":"right"})"), chosen, 1, 1)
				.value->random_stage);
		check(parse_command(
				  envelope_in_game(R"("type":"continue_game","gameNumber":1,"score":{"left":0,"right":0},"replay":"draw","stage":"random")"), chosen, 1, 1)
				  .error == "bad_random_stage");
		check(parse_command(envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1},"stage":"same")"), chosen, 1, 1).error ==
			  "bad_random_stage");
		check(parse_command(envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1},"stage":"")"), chosen, 1, 1).error ==
			  "bad_random_stage");
		check(parse_command(envelope(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0},"stage":"random")"), session, 1, 1).error ==
			  "bad_random_stage");
		check(parse_command(envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1},"stage":true)"), chosen, 1, 1).error ==
			  "changed_set_values");
	}
}

PBD_TEST(PbdSetChannel, ASelectedSetReportsThePicksTheGameApplied)
{
	const auto session = fixed_session();
	const auto chosen = selected_session();
	// Events of an in-game set report what the game applied, within the native table bounds.
	check(valid_event_payload("game_started", picks(1, 0x0b, 0x4f, 0x4d), chosen));
	check(!valid_event_payload("game_started", picks(1, 0x0b, 0x4f, 0x4d), session));
	check(!valid_event_payload("game_started", picks(1, max_stage_id + 1, 12, 32), chosen));
	check(!valid_event_payload("game_started", picks(1, 17, max_character_row + 1, 32), chosen));
}

#ifdef _WIN32
PBD_TEST(PbdSetChannel, APublishedManifestSurvivesAWindowsSharingDenial)
{
	const pbd::test::temporary_directory folder;
	const auto file = folder.path / "set-session.json";
	{
		std::ofstream out(file, std::ios::binary);
		out << sample_document;
	}
	const HANDLE locked = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	check(locked != INVALID_HANDLE_VALUE);
	unsigned reads = 0;
	const auto admitted = pbd::launcher_files::read_published([&]
		{
			++reads;
			auto result = read_manifest(folder.path, supported);
			if (reads == 1)
				check(CloseHandle(locked));
			return result;
		},
		[&]
		{
			return reads == 1;
		});
	check(reads == 2 && admitted.value && admitted.value->session_id == "session-1");
}

PBD_TEST(PbdSetChannel, ACommandAnotherProgramHoldsWaitsLikeOneNotWrittenYet)
{
	const auto session = fixed_session();
	const pbd::test::temporary_directory folder;
	const auto& directory = folder.path;
	{
		std::ofstream file(directory / "set-command-1.json", std::ios::binary);
		file << next_fixed_game;
	}
	channel retry(directory, session);
	const auto file = directory / "set-command-1.json";
	const auto denied = [&]
	{
		const HANDLE locked = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		check(locked != INVALID_HANDLE_VALUE);
		const auto result = retry.next_command(1);
		check(CloseHandle(locked));
		check(!result.value && retry.last_command() == 0);
		return result.error;
	};
	for (int look = 0; look < 3; ++look)
		check(denied() == "unavailable", "the set goes on for as long as the file is held");
	check(retry.next_command(1).value && retry.last_command() == 0);
	{
		std::ofstream malformed(file, std::ios::binary | std::ios::trunc);
		malformed << "{";
	}
	const auto invalid = retry.next_command(1);
	check(!invalid.value && !invalid.error.empty() && invalid.error != "unavailable");
	{
		std::ofstream restored(file, std::ios::binary | std::ios::trunc);
		restored << next_fixed_game;
	}
	check(retry.next_command(1).value && retry.last_command() == 0);
}
#endif

PBD_TEST(PbdSetChannel, AChannelWritesEachEventOnce)
{
	const auto session = fixed_session();
	const pbd::test::temporary_directory folder;
	const auto& directory = folder.path;
	{
		std::ofstream file(directory / "set-session.json", std::ios::binary);
		file << sample_document;
	}
	check(read_manifest(directory, supported).value);
	check(!read_manifest("relative", supported).value);
	channel output(directory, session);
	check(output.write_event("game_started", picks()));
	check(output.last_event() == 1);
	const auto event = read_text(directory / "set-event-1.json");
	check(event.value);
	const auto parsed_event = json_parser(*event.value).parse();
	check(parsed_event.value && is(parsed_event.value->find("type"), "game_started"));
	check(is(parsed_event.value->find("sessionId"), "session-1"));
	check(parsed_event.value->find("serial")->text == "1");
	check(std::regex_match(parsed_event.value->find("at")->text, std::regex("[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\\.[0-9]{3}Z")));
	{
		std::ofstream file(directory / "set-command-1.json", std::ios::binary);
		file << next_fixed_game;
	}
	const auto command = output.next_command(1);
	check(command.value && output.last_command() == 0);
	check(output.acknowledge(*command.value));
	check(output.last_command() == 1 && output.last_event() == 2);
	check(!output.acknowledge(*command.value));
	check(!output.next_command(2).value && output.next_command(2).error == "unavailable");
	{
		std::ofstream file(directory / "set-event-3.json", std::ios::binary);
		file << "immutable previous fact";
	}
	check(output.write_event("between_games_ready", json_value::object({{"gameNumber", json_value::number(1)}})));
	check(output.last_event() == 3 && output.ending_pending() && output.retrying());
	check(read_text(directory / "set-event-3.json").value == "immutable previous fact");
	check(!std::filesystem::exists(directory / "set-event-4.json"));
}

PBD_TEST(PbdSetChannel, LostEventOutputLeavesTheFirstBlockedCommandInPlace)
{
	for (const bool ending : {false, true})
	{
		const pbd::test::temporary_directory folder;
		channel output(folder.path, fixed_session());
		std::ofstream(folder.path / "set-event-1.json") << "earlier event";
		check(!output.write_event("command_applied", json_value::object({{"commandSerial", json_value::number(1)}})) && output.output_failed());
		const auto file = folder.path / "set-command-1.json";
		if (ending)
		{
			std::ofstream(file) << envelope(R"("type":"end_set","reason":"service_lost")");
			const auto command = output.next_command(1);
			check(command.value && command.value->kind == command_kind::end_set);
			continue;
		}
		std::ofstream(file) << next_fixed_game;
		const auto first = output.next_command(1);
		check(!first.value && first.error == output.error());
		// The first immutable command cannot be acknowledged. No later serial can replace it.
		std::filesystem::rename(file, folder.path / "held.json");
		const auto again = output.next_command(1);
		check(!again.value && again.error == first.error && !output.last_command());
	}
}

PBD_TEST(PbdSetChannel, ABlockedSerialCannotAdmitAMissingStartAnotherGameOrASecondResult)
{
	for (const std::string_view fault : {"no start", "other game", "second result"})
	{
		const pbd::test::temporary_directory folder;
		channel output(folder.path, fixed_session());
		const auto blocked = folder.path / "set-event-1.json";
		std::ofstream(blocked) << "another session";
		if (fault != "no start")
			check(output.write_event("game_started", picks()));
		auto payload = picks(fault == "other game" ? 2u : 1u);
		payload.fields.emplace_back("winner", json_value::string("left"));
		payload.fields.emplace_back("roundWins", json_value::object({{"left", json_value::number(3)}, {"right", json_value::number(1)}}));
		if (fault == "second result")
			check(output.write_event("game_result", payload));
		const auto before = output.last_event();
		check(!output.write_event("game_result", payload) && !output.valid() && output.last_event() == before);
		check(read_text(blocked).value == "another session");
		check(std::filesystem::remove(blocked) && output.flush());
		check(!std::filesystem::exists(folder.path / ("set-event-" + std::to_string(before + 1) + ".json")));
	}
}

PBD_TEST(PbdSetChannel, AResultRepeatsThePicksItsGameStartedWith)
{
	const auto chosen = selected_session();
	const pbd::test::temporary_directory folder;
	const auto& directory = folder.path;
	// An in-game set writes its own schema, and a game's result must repeat the picks its start reported.
	const auto chosen_result = [](std::uint32_t stage, std::uint32_t left, std::uint32_t right)
	{
		auto payload = picks(1, stage, left, right);
		payload.fields.emplace_back("winner", json_value::string("right"));
		payload.fields.emplace_back("roundWins", json_value::object({{"left", json_value::number(1)}, {"right", json_value::number(3)}}));
		return payload;
	};
	const auto in_game_dir = directory / "in-game";
	check(std::filesystem::create_directory(in_game_dir));
	channel chosen_output(in_game_dir, chosen);
	check(chosen_output.write_event("game_started", picks(1, 0x0b, 0x4f, 0x4d)));
	const auto chosen_event = read_text(in_game_dir / "set-event-1.json");
	check(chosen_event.value);
	const auto parsed_event = json_parser(*chosen_event.value).parse();
	check(parsed_event.value && is(parsed_event.value->find("schema"), "pbd-set-contract-2"));
	{
		const auto other_dir = directory / "in-game-other";
		check(std::filesystem::create_directory(other_dir));
		channel other_output(other_dir, chosen);
		check(!other_output.write_event("game_result", chosen_result(0x0b, 0x4f, 0x4d)));
		check(other_output.error() == "event_picks_changed" && other_output.last_event() == 0);
	}
	{
		const auto other_dir = directory / "in-game-changed";
		check(std::filesystem::create_directory(other_dir));
		channel other_output(other_dir, chosen);
		check(other_output.write_event("game_started", picks(1, 0x0b, 0x4f, 0x4d)));
		check(!other_output.write_event("game_result", chosen_result(0x0b, 0x4f, 0x0c)));
		check(other_output.error() == "event_picks_changed" && other_output.last_event() == 1);
	}
	check(chosen_output.write_event("game_result", chosen_result(0x0b, 0x4f, 0x4d)));
	{
		std::ofstream file(in_game_dir / "set-command-1.json", std::ios::binary);
		file << next_selected_game;
	}
	const auto chosen_next = chosen_output.next_command(1);
	check(chosen_next.value && chosen_output.continue_naturally(*chosen_next.value));
	check(chosen_output.identity().game_number == 2 && chosen_output.last_event() == 3);
	// The next game chooses again: its result needs its own start.
	auto second_result = chosen_result(0x0b, 0x4f, 0x4d);
	second_result.fields[0].second = json_value::number(2);
	check(!chosen_output.write_event("game_result", second_result) && chosen_output.error() == "event_picks_changed");
}

PBD_TEST(PbdSetChannel, AnInvalidEventIsNotWritten)
{
	const auto session = fixed_session();
	const pbd::test::temporary_directory folder;
	const auto& directory = folder.path;
	channel poisoned(directory, session);
	auto result_payload = picks();
	result_payload.fields.emplace_back("winner", json_value::string("left"));
	result_payload.fields.emplace_back("roundWins", json_value::object({{"left", json_value::number(2)}, {"right", json_value::number(1)}}));
	check(!poisoned.write_event("game_result", result_payload));
	check(poisoned.last_event() == 0 && poisoned.error() == "invalid_event_payload");
}

// Join Battle against the same opponent: next_set names the new set under the completed set's envelope, and only its
// identity and first-to may differ.
PBD_TEST(PbdSetChannel, ANextSetMayChangeOnlyItsIdentityAndLength)
{
	using namespace pbd::set_channel;
	const auto session = *parse_manifest(sample_document, supported).value;
	const auto chosen = *parse_manifest(in_game_manifest_text, supported).value;
	const auto& fields = next_set_fields;
	const auto text = envelope(fields);
	const auto parsed = parse_command(text, session, 1, 1);
	check(parsed.value && parsed.value->kind == command_kind::next_set);
	check(parsed.value->next_set_id == "set-2" && parsed.value->next_match_id == "match-2" && parsed.value->first_to_games == 3);
	check(parsed.value->game_number == 1 && parsed.value->games.left == 0 && parsed.value->games.right == 0 && !parsed.value->rematch);
	// The game number of the completed set does not matter: a set may end at any game.
	check(parse_command(text, session, 1, 3).value);
	check(parse_command(envelope_in_game(fields), chosen, 1, 2).value);
	// The envelope still names the completed set and its schema.
	check(parse_command(changed(text, "\"setId\":\"set-1\"", "\"setId\":\"set-2\""), session, 1, 1).error == "bad_command_envelope");
	check(parse_command(envelope_in_game(fields), session, 1, 1).error == "bad_command_envelope");
	check(parse_command(text, session, 2, 1).error == "bad_command_envelope");
	// A new identity, game 1 at 0-0, and a first-to the manifest would admit.
	for (const auto& [from, to] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
			 {"\"nextSetId\":\"set-2\"", "\"nextSetId\":\"set-1\""}, {"\"matchId\":\"match-2\"", "\"matchId\":\"match-1\""},
			 {"\"nextSetId\":\"set-2\",", ""}, {"\"matchId\":\"match-2\",", ""}, {"\"nextSetId\":\"set-2\"", "\"nextSetId\":\"set 2\""},
			 {"\"nextSetId\":\"set-2\"", "\"nextSetId\":2"}, {"\"gameNumber\":1", "\"gameNumber\":2"}, {"\"left\":0", "\"left\":1"},
			 {"\"firstToGames\":3", "\"firstToGames\":0"}, {"\"firstToGames\":3", "\"firstToGames\":11"}, {"\"firstToGames\":3,", ""},
			 {",\"rules\":{\"firstToGames\":3,\"roundsPerGame\":3}", ""}, {"\"gameNumber\":1,", ""}})
		check(parse_command(changed(text, from, to), session, 1, 1).error == "bad_next_set");
	// The refusal of the command with `extra` fields added; empty when it is accepted.
	const auto with = [&](std::string_view extra, bool in_game_set = false)
	{
		const auto added = fields + std::string(extra);
		if (in_game_set)
			return parse_command(envelope_in_game(added), chosen, 1, 1).error;
		return parse_command(envelope(added), session, 1, 1).error;
	};
	const auto edited = [&](std::string_view from, std::string_view to)
	{
		return parse_command(changed(text, from, to), session, 1, 1).error;
	};
	check(with(R"(,"replay":"draw")") == "bad_next_set" && with(R"(,"load":{})") == "bad_rematch_load");
	// Everything but the first-to stays, and may only be repeated.
	check(edited("\"roundsPerGame\":3", "\"roundsPerGame\":5") == "changed_set_values");
	check(edited("\"roundsPerGame\":3}", "\"roundsPerGame\":3,\"allowJinpachi\":false}").empty());
	check(edited("\"roundsPerGame\":3}", "\"roundsPerGame\":3,\"allowJinpachi\":true}") == "changed_set_values");
	check(with(R"(,"stage":{"rule":"fixed","id":17})").empty());
	check(with(R"(,"stage":{"rule":"fixed","id":23})") == "changed_set_values");
	check(with(R"(,"stage":"random")") == "changed_set_values" && with(R"(,"stage":"random")", true) == "changed_set_values");
	check(with(R"(,"stage":{"rule":"in_game","picker":"right"})", true).empty());
	const std::string nina = R"("character":{"id":"nina_williams","row":12}})";
	check(with(R"(,"left":{"memberId":"left-member",)" + nina).empty());
	check(with(R"(,"left":{"memberId":"right-member",)" + nina) == "changed_set_values");
	check(with(R"(,"right":{"memberId":"right-member",)" + nina) == "changed_set_values");
	check(with(R"(,"right":{"memberId":"right-member","character":null})", true).empty());
	// Each player's rank for the new set: optional per side, null or left out for none, with or without a repeated member or
	// character, in either kind of set.
	{
		const auto ranked = parse_command(envelope(fields + R"(,"left":{"memberId":"left-member","rank":11},"right":{"rank":null})"), session, 1, 1);
		check(ranked.value && ranked.value->ranks[0] == 11u && !ranked.value->ranks[1]);
		check(!parsed.value->ranks[0] && !parsed.value->ranks[1]);
		const auto both =
			parse_command(envelope_in_game(fields + R"(,"left":{"rank":0},"right":{"memberId":"right-member","character":null,"rank":36})"), chosen, 1, 1);
		check(both.value && both.value->ranks[0] == 0u && both.value->ranks[1] == 36u);
		check(with(R"(,"left":{"memberId":"left-member",)" + nina.substr(0, nina.size() - 1) + R"(,"rank":12})").empty());
		for (const auto bad : {R"(,"left":{"rank":37})", R"(,"left":{"rank":-1})", R"(,"left":{"rank":"eleven"})", R"(,"left":11)"})
			check(with(bad) == "bad_next_set", bad);
		check(with(R"(,"left":{"memberId":"right-member","rank":11})") == "changed_set_values");
		check(with(R"(,"right":{"rank":11,)" + nina) == "changed_set_values");
	}
	// Join Battle is offered to both players after a set.
	for (const std::string role : {"winner", "loser"})
	{
		const auto offer = parse_command(envelope(R"("type":"show_post_set","role":")" + role +
												  R"(","allowedActions":["join_battle","leave_seat"],"challengerWaiting":false)"),
			session, 1, 1);
		check(offer.value, role);
	}
	const auto twice = R"("type":"show_post_set","role":"winner","allowedActions":["join_battle","join_battle"],"challengerWaiting":false)";
	check(parse_command(envelope(twice), session, 1, 1).error == "bad_actions");
}

// ranked-notices-1's set command fields: vs_cards' mode and fighter captions, rank_stakes' placement counts. Display only: an
// invalid one is read as left out and named for the log, and never refuses the command, which would end the set.
PBD_TEST(PbdSetChannel, AnInvalidNoticeFieldIsLeftOutAndNamed)
{
	using namespace pbd::set_channel;
	const auto session = *parse_manifest(sample_document, supported).value;
	const auto cards = [&](const std::string& fields)
	{
		return parse_command(envelope(R"("type":"vs_cards","visible":true,)" + fields), session, 1, 1);
	};
	const std::string sides =
		R"("left":{"language":"EN","region":"N. America","character":"FIGHTER BRAVO"},"right":{"language":"","region":"","character":"FIGHTER ALPHA-1"})";
	const auto ranked = cards(R"("mode":"ranked",)" + sides);
	check(ranked.value && ranked.value->mode == card_mode::ranked && ranked.value->ignored.empty());
	check(ranked.value->characters[0] == "FIGHTER BRAVO" && ranked.value->characters[1] == "FIGHTER ALPHA-1");
	check(cards(R"("mode":"quick",)" + sides).value->mode == card_mode::quick);
	// Left out: a lobby room, and a set that picks in the stock select.
	const auto plain = cards(R"("left":{"language":"EN","region":""},"right":{"language":"","region":""})");
	check(plain.value && plain.value->mode == card_mode::none && plain.value->characters[0].empty() && plain.value->ignored.empty());
	// Invalid: read as left out, named, never refused.
	const auto odd = cards(R"("mode":"casual","left":{"language":"EN","region":"","character":"BRAVOé"},"right":{"language":"","region":"","character":""})");
	check(odd.value && odd.value->mode == card_mode::none && odd.value->characters[0].empty() && odd.value->characters[1].empty());
	check(odd.value->ignored == std::vector<std::string>{"vs_cards.left.character", "vs_cards.right.character", "vs_cards.mode"});
	const auto long_name =
		cards(R"("left":{"language":"","region":"","character":"XXXXXXXXXXXXXXXXXXXXXXXXX"},"right":{"language":"","region":"","character":7})");
	check(long_name.value && long_name.value->characters[0].empty() && long_name.value->ignored.size() == 2);
	for (const std::size_t length : {4096u, 4097u})
	{
		const auto oversized = cards(R"("left":{"character":")" + std::string(length, 'X') + R"("})");
		check(oversized.value && oversized.value->characters[0].empty() && oversized.value->ignored.size() == 1);
	}
	check(!cards(R"("other":")" + std::string(4097, 'X') + "\"").value);
	check(
		cards(R"("left":{"language":"","region":"","character":"XXXXXXXXXXXXXXXXXXXXXXXX"},"right":{"language":"","region":""})").value->characters[0].size() ==
		24);

	const auto stakes = [&](const std::string& left_extra, const std::string& right_extra)
	{
		return parse_command(envelope(R"("type":"rank_stakes","left":{"win":"place","winRank":0,"loss":"place","lossRank":0)" + left_extra +
									  R"(},"right":{"win":"none","winRank":12,"loss":"demote","lossRank":11)" + right_extra + "}"),
			session, 1, 1);
	};
	const auto placing = stakes(R"(,"placement":{"done":2,"total":5})", "");
	check(placing.value && placing.value->placements[0] == pbd::rank_stakes::placement{2, 5} && !placing.value->placements[1]);
	check(placing.value->ignored.empty());
	// The count is not part of the stakes the two PCs agree on.
	check(pbd::rank_stakes::stakes_word(placing.value->stakes) == pbd::rank_stakes::stakes_word(stakes("", "").value->stakes));
	check(stakes(R"(,"placement":{"done":4,"total":4})", R"(,"placement":null)").value->ignored.empty());
	for (const auto bad : {R"(,"placement":{"done":6,"total":5})", R"(,"placement":{"done":0,"total":0})", R"(,"placement":{"done":0,"total":11})",
			 R"(,"placement":{"done":1})", R"(,"placement":5)", R"(,"placement":{"done":-1,"total":5})"})
	{
		const auto read = stakes(bad, "");
		check(read.value && !read.value->placements[0] && read.value->ignored == std::vector<std::string>{"rank_stakes.left.placement"}, bad);
	}
}

// The channel acknowledges next_set under the completed set, then writes and reads under the new one; both cursors continue.
PBD_TEST(PbdSetChannel, ANextSetMovesTheChannelToItsIdentity)
{
	using namespace pbd::set_channel;
	const auto session = *parse_manifest(sample_document, supported).value;
	// The left player was promoted by the finished set; the right player's rank is not named and stays.
	const auto text = envelope(next_set_fields + R"(,"left":{"rank":11})");
	const pbd::test::temporary_directory scratch;
	const auto& directory = scratch.path;
	{
		channel output(directory, session);
		const auto write = [&](std::uint64_t serial, const std::string& value)
		{
			std::ofstream file(directory / ("set-command-" + std::to_string(serial) + ".json"), std::ios::binary);
			file << value;
		};
		const auto event = [&](std::uint64_t serial)
		{
			const auto source = read_text(directory / ("set-event-" + std::to_string(serial) + ".json"));
			check(source.value);
			auto value = json_parser(*source.value).parse();
			check(value.value);
			return *value.value;
		};
		write(1, text);
		const auto next = output.next_command(2);
		check(next.value);
		// Only a next_set command with a new identity moves the channel to a new set.
		auto other = *next.value;
		other.kind = command_kind::continue_game;
		check(!output.next_set(other) && output.healthy() && output.last_event() == 0);
		auto same = *next.value;
		same.next_set_id = "set-1";
		check(!output.next_set(same) && output.last_event() == 0);
		auto large = *next.value;
		large.next_set_id.assign(64, 'S');
		bool accepted;
		{
			pbd::test::failing_allocations fail;
			accepted = output.next_set(large);
		}
		check(!accepted && output.last_event() == 0);
		check(output.next_set(*next.value));
		check(output.last_command() == 1 && output.last_event() == 1);
		const auto acknowledged = event(1);
		check(is(acknowledged.find("type"), "command_applied") && is(acknowledged.find("setId"), "set-1"));
		const auto& adopted = output.identity();
		check(adopted.set_id == "set-2" && adopted.match_id == "match-2" && adopted.first_to_games == 3 && adopted.game_number == 1);
		check(adopted.games.left == 0 && adopted.games.right == 0 && adopted.session_id == "session-1" && adopted.local_side == side::left);
		check(adopted.left.row == 12 && adopted.right.row == 32 && adopted.stage_id == 17 && adopted.rounds_per_game == 3);
		check(adopted.left.rank == 11 && adopted.right.rank == 0);
		check(output.write_event("game_started", picks()));
		const auto started = event(2);
		check(is(started.find("setId"), "set-2") && started.find("serial")->text == "2" && started.find("gameNumber")->text == "1");
		// The completed set's envelope is refused from now on; the new set's commands continue the serial.
		write(2, envelope(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0})", 2));
		check(output.next_command(1).error == "bad_command_envelope");
		const auto third = envelope(R"("type":"continue_game","gameNumber":3,"score":{"left":2,"right":0})", 2);
		write(2, changed(third, "\"setId\":\"set-1\"", "\"setId\":\"set-2\""));
		// First to 3: a score of 2 is now within the set.
		const auto continued = output.next_command(2);
		check(continued.value && continued.value->games.left == 2);
	}
}

// The renderer makes the set's screens for a lobby set configured at launch and for a game held ready for one, which binds
// its set only after the overlays exist. The set channel itself stays the one configured at launch.
PBD_TEST(PbdSetChannel, AHeldGameAsksForTheSetScreens)
{
	using pbd::set_channel::requested_directory;
	using pbd::set_channel::set_screens_requested;
	pbd::test::test_switches switches{{"PBD_SET_CHANNEL", std::nullopt}, {"PBD_MATCH_STANDBY_CHANNEL", std::nullopt}};
	check(!set_screens_requested(), "a game with no set makes no set screens");
	switches.set({{"PBD_SET_CHANNEL", ""}, {"PBD_MATCH_STANDBY_CHANNEL", ""}});
	check(!set_screens_requested(), "empty switches are off");

	const auto native = std::filesystem::temp_directory_path() / u8"pbd-held-set-\u00e9";
	const auto channel = pbd::env::to_utf8(native);
	switches.set("PBD_MATCH_STANDBY_CHANNEL", channel);
	check(set_screens_requested(), "a game held ready for a set makes its screens");
	check(!requested_directory(), "a held game has no set channel until it binds one");
	check(pbd::costume_panel::requested(set_screens_requested(), false, false), "standby creates the picker before either side is assigned");

	switches.set("PBD_MATCH_STANDBY_CHANNEL", std::nullopt);
	switches.set("PBD_SET_CHANNEL", channel);
	check(set_screens_requested() && requested_directory() == native, "a set configured at launch");
	check(pbd::costume_panel::requested(set_screens_requested(), false, false), "cold online starts create the same picker");
}
