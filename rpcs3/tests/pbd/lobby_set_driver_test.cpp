#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "lobby_set_driver_model.h"
#include "failing_allocations.h"
#include "Emu/PBD/core/match/pbd_set_leave.h"
#include "Emu/PBD/core/match/pbd_set_waiting_commands.h"
#include "Emu/PBD/core/util/pbd_base64.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

using pbd::test::check;
using namespace lobby_test_state;

PBD_TEST(PbdLobbySetDriver, ALeaveKeepsTheFirstAcceptedSerialAcrossExceptions)
{
	for (const std::string_view fault : {"before", "after", "persistent"})
	{
		const pbd::test::temporary_directory scratch;
		channel events(scratch.path, identity(), true);
		unsigned attempts = 0;
		const bool accepted = pbd::lobby_set::publish_leave(events, [&]
			{
				++attempts;
				if (fault == "persistent" || (attempts == 1 && fault == "before"))
					throw std::bad_alloc{};
				const bool queued = events.write_event("leave", json_value::object({{"action", json_value::string("leave_seat")},
																	{"cause", json_value::string("stop_request")}}));
				if (fault == "after")
					throw std::bad_alloc{};
				return queued;
			});
		check(accepted == (fault != "persistent") && attempts == (fault == "after" ? 1u : 2u));
		check(events.flush() && events.last_event() == (accepted ? 1u : 0u));
		if (accepted)
		{
			auto text = read_text(scratch.path / "set-event-1.json");
			check(text.value && text.value->find("stop_request") != std::string::npos);
		}
	}
}

PBD_TEST(PbdLobbySetDriver, HealthProgressUsesOnlyConfirmedUnfinishedRounds)
{
	sample_document test;
	check(test.begin() && !test.driver.confirmed_progress());
	check(test.record(0, phase::vs) && test.record(1, phase::character_intro) && test.publish(2));
	check(!test.driver.confirmed_progress(), "selection and character intro cannot supply a live round score");
	check(test.record(2, phase::round_intro) && test.record(3, phase::fight) && test.publish(4));
	const pbd::session_health::progress initial{1, {0, 0}};
	check(test.driver.confirmed_progress() == initial);
	check(test.record(4, phase::round_result, 1, 0));
	check(test.driver.confirmed_progress() == initial, "a speculative round win escaped before confirmation");
	check(test.record(4, phase::round_result, 0, 1) && test.publish(5));
	check(test.driver.confirmed_progress() == pbd::session_health::progress{1, {0, 1}},
		"corrected confirmation did not replace the speculative winner");
	check(test.record(5, phase::round_intro) && test.record(6, phase::fight) && test.publish(7));
	check(test.record(7, phase::round_result, 3, 1) && test.publish(8) && !test.driver.healthy());
	check(!test.driver.confirmed_progress(), "a refused native result retained usable health evidence");
	sample_document decided;
	check(decided.begin() && decided.record(0, phase::vs) && decided.record(1, phase::character_intro));
	for (unsigned round = 0; round < 3; ++round)
	{
		const auto boundary = 2 + round * 3;
		check(decided.record(boundary, phase::round_intro) && decided.record(boundary + 1, phase::fight));
		check(decided.record(boundary + 2, phase::round_result, round + 1, 0));
	}
	check(decided.publish(11) && !decided.driver.complete() && !decided.driver.confirmed_progress(),
		"the deciding round must clear unfinished progress before the later match-end observation");
	sample_document completed, drawn;
	check(completed.begin() && drawn.begin());
	completed.won_game();
	drawn.drawn_game();
	check(!completed.driver.confirmed_progress() && !drawn.driver.confirmed_progress(),
		"a decided game must use its agreed result rather than unfinished-round health");
}

PBD_TEST(PbdLobbySetDriver, ConfirmedRefusalRetainsTheRejectedObservationRatherThanTheNewestSample)
{
	// A bad phase or score arrives mid-fight. By the time it is confirmed the players have already played on.
	for (unsigned variant = 0; variant < 3; ++variant)
	{
		sample_document test;
		check(test.begin());
		check(test.record(0, phase::vs) && test.record(1, phase::character_intro));
		check(test.record(2, phase::round_intro) && test.record(3, phase::fight));
		check(test.publish(4) && !test.driver.last_refusal());
		observation bad;
		bad.boundary = 4;
		bad.native_phase = variant ? phase::round_result : phase::loading;
		bad.phase_verified = variant != 0;
		bad.result_verified = true;
		bad.score_left = variant == 2 ? 2 : 0; // one round cannot raise a count by two
		auto picks = applied(17, 12, 32);
		picks.pending_phase = variant ? 6 : 13;
		check(test.driver.record(bad, picks));
		check(test.record(5, phase::fight)); // A newer speculative sample cannot explain an earlier confirmed refusal.
		check(test.publish(6) && !test.driver.healthy());
		const auto rejected = test.driver.last_refusal();
		check(rejected && rejected->phase.boundary == 4 && rejected->picks.pending_phase == picks.pending_phase);
		check(rejected->phase.phase_verified == bad.phase_verified && rejected->phase.result_verified == bad.result_verified);
		check(rejected->reason == (variant == 0 ? refusal::phase_unverified : variant == 1 ? refusal::outcome_invalid :
																							 refusal::score_invalid));
		check(!test.driver.complete() && !test.driver.sealed_game());
		const auto serial = test.events.last_event();
		check(test.publish(7) && test.events.last_event() == serial && test.driver.last_refusal()->phase.boundary == 4);
	}
}

PBD_TEST(PbdLobbySetDriver, ARefusedFightIsPlayedToItsExitBeforeItsRefusalIsWritten)
{
	sample_document test;
	check(test.begin() && test.record(0, phase::vs) && test.record(1, phase::character_intro));
	check(test.record(2, phase::round_intro) && test.record(3, phase::fight) && test.publish(4));
	const auto serial = test.events.last_event();
	// One round cannot raise a count by two.
	check(test.record(4, phase::round_result, 2, 0) && test.publish(5));
	check(test.driver.active() && test.driver.can_continue() && !test.driver.healthy());
	check(test.driver.held_refusal() == std::string_view("native_result_unverified"));
	for (std::uint32_t at = 5; at < 9000; ++at)
		check(test.record(at, phase::fight) && !test.driver.needs_confirmation(at) && test.publish(at + 1));
	check(!test.driver.sealed_game() && !test.driver.complete() && !test.driver.confirmed_progress());
	check(!test.driver.leave_seat("stop_request") && !test.driver.leave_peer_wait());
	check(test.events.last_event() == serial, "the lobby was told before the fight was left");
	// An exit that only a prediction has seen does not count.
	check(test.record(9001, phase::match_end) && test.publish(9000) && test.driver.active());
	check(test.record(9000, phase::fight) && !test.publish(9001));
	check(!test.driver.can_continue() && test.events.last_event() == serial + 1);
	check(is(test.read(serial + 1).find("code"), "native_result_unverified"));
	test.driver.write_refusal();
	check(!test.publish(9002) && test.events.last_event() == serial + 1);
}

PBD_TEST(PbdLobbySetDriver, ARefusedFightThatIsNeverLeftWritesItsRefusalOnce)
{
	sample_document test;
	check(test.begin() && test.record(0, phase::vs) && test.record(1, phase::character_intro));
	check(test.record(2, phase::round_intro) && test.record(3, phase::fight) && test.publish(4));
	const auto serial = test.events.last_event();
	// A confirmed update that ran and left no observation.
	check(test.publish(5) && test.driver.active() && test.events.last_event() == serial);
	test.driver.write_refusal();
	test.driver.write_refusal();
	check(test.events.last_event() == serial + 1 && is(test.read(serial + 1).find("code"), "confirmed_phase_missing"));
	check(!test.driver.can_continue());
}

PBD_TEST(PbdLobbySetDriver, LosingTheFinalRefusalCannotReopenTheSet)
{
	sample_document test;
	check(test.begin() && test.record(0, phase::vs) && test.record(1, phase::character_intro));
	check(test.record(2, phase::round_intro) && test.record(3, phase::fight) && test.publish(4));
	const auto serial = test.events.last_event();
	check(test.publish(5) && test.driver.held_refusal());
	bool written;
	{
		const pbd::test::failing_allocations fail;
		written = test.driver.write_refusal();
	}
	check(!written && !test.driver.can_continue() && !test.driver.held_refusal());
	test.driver.write_refusal();
	check(test.events.last_event() == serial && !test.driver.leave_seat("stop_request"));
}

PBD_TEST(PbdLobbySetDriver, ARefusalBeforeOrAfterTheFightIsWrittenAtOnce)
{
	sample_document before, after;
	// A round result for a fight that never started.
	check(before.begin() && before.record(0, phase::vs) && before.record(1, phase::round_result) && !before.publish(2));
	// An exit while a round is still being fought.
	check(after.begin() && after.record(0, phase::vs) && after.record(1, phase::character_intro));
	check(after.record(2, phase::round_intro) && after.record(3, phase::fight) && after.publish(4));
	check(after.record(4, phase::match_end) && !after.publish(4));
	for (auto* test : {&before, &after})
	{
		check(!test->driver.can_continue());
		check(is(test->read(test->events.last_event()).find("type"), "contract_error"));
	}
}

// Game 3 of a first-to-two set at one game each. The rounds stand 1-2 when a double K.O. gives both fighters a round in the
// same update (2-3, read while the game shows the round result). The right side alone has the three rounds to win, so it
// takes the game 3-2 and the set 2-1.
PBD_TEST(PbdLobbySetDriver, ADrawnRoundAtMatchPointGivesTheGameToTheSideThatReachesTheRoundsToWin)
{
	sample_document test(2, false, false, {}, [](manifest& m)
		{
			m.game_number = 3;
			m.games = {1, 1};
		});
	check(test.begin());
	check(test.record(0, phase::vs) && test.record(1, phase::character_intro));
	const std::array<std::pair<std::uint32_t, std::uint32_t>, 3> traded{{{0, 1}, {1, 1}, {1, 2}}};
	std::uint32_t boundary = 2;
	for (const auto& [left, right] : traded)
	{
		check(test.record(boundary++, phase::round_intro) && test.record(boundary++, phase::fight));
		check(test.record(boundary++, phase::round_result, left, right));
	}
	check(test.record(boundary++, phase::round_intro) && test.record(boundary++, phase::fight));
	auto shown = applied(17, 12, 32);
	shown.pending_phase = 6;
	check(test.record(boundary++, phase::round_result, 2, 3, winner::none, shown));
	check(test.publish(boundary) && !test.driver.last_refusal(), "a round that both fighters won was refused");
	check(test.driver.healthy() && !test.driver.confirmed_progress(), "the deciding round must clear unfinished progress");
	check(boundary == 14 && test.record(14, phase::match_end, 2, 3, winner::right));
	check(test.publish(14) && test.driver.complete() && test.events.last_event() == 4);
	const auto result = test.read(3), ended = test.read(4);
	check(is(result.find("type"), "game_result") && is(result.find("winner"), "right") && !result.find("outcome"));
	check(result.find("roundWins")->find("left")->text == "2" && result.find("roundWins")->find("right")->text == "3");
	check(is(ended.find("type"), "set_ended") && is(ended.find("winner"), "right") &&
		  is(ended.find("reason"), "completed"));
	check(ended.find("score")->find("left")->text == "1" && ended.find("score")->find("right")->text == "2");
	const auto sealed = test.driver.sealed_game();
	check(sealed && sealed->terminal && sealed->outcome == winner::right &&
		  sealed->games.left == 1 && sealed->games.right == 2);
}

PBD_TEST(PbdLobbySetDriver, InitialResourcePolicyIsRecordedAtTheCleanOrigin)
{
	sample_document test;
	pbd::lobby_set::clean_start start{123, 7, std::string(64, 'b'), "NPUB30009", true};
	start.direct_start = true;
	check(test.driver.begin(0, 0x8000007b, std::move(start)));
	check(test.record(0, phase::vs));
	check(test.record(1, phase::character_intro));
	check(test.publish(2));
	const auto started = test.read(1);
	check(started.find("start")->find("inputPolicy")->find("directStart")->truth);
}

PBD_TEST(PbdLobbySetDriver, CurrentGameCapsuleKeepsItsNativeRecordAndRefusesOtherGames)
{
	// A rematch must not inherit a stale start record from another load, even when the players kept their picks.
	for (const auto source_game : {2u, 33u, 65535u})
		for (unsigned variant = 0; variant < 6; ++variant)
		{
			const auto bytes = std::make_shared<const std::string>(serialize(json_value::object({{"type", json_value::string("game_start")},
				{"draftRevision", json_value::number(2)}, {"source", json_value::string(variant == 4 ? "fixture-live-runtime" : "live-game")},
				{"game", json_value::number(variant == 5 ? 65536u : source_game)}, {"generation", json_value::number(variant == 1 ? 8 : 7)},
				{"boundary", json_value::number(variant == 2 ? 20 : 0)},
				{"capsule", json_value::object({{"schema", json_value::string("pbd-game-start-capsule-draft-2")},
								{"sessionSeed", json_value::number(variant == 3 ? 124 : 123)}})}})));
			sample_document test(1, false, false, [bytes]
				{
					return bytes;
				});
			check(test.begin());
			test.won_game();
			const auto started = test.read(1);
			const auto* record = started.find("gameStartCapsule");
			check((record != nullptr) == (variant == 0));
			if (record)
			{
				check(serialize(*record) == *bytes);
				check(started.find("gameStartEmulatorSha256")->text == std::string(64, 'e'));
			}
			check(test.driver.complete());
		}
}

PBD_TEST(PbdLobbySetDriver, AnUnavailableCapsuleKeepsTheOrdinaryGameAndStream)
{
	sample_document test(1, false, false, []() -> std::shared_ptr<const std::string>
		{
			throw 1;
		});
	check(test.begin());
	test.won_game();
	check(!test.read(1).find("gameStartCapsule") && test.driver.complete());
	check(test.record_lost == "an exception of unknown type", "the missing record is not reported");
}

PBD_TEST(PbdLobbySetDriver, SpectatorChunkKeepsTheExactBytesAndFieldOrder)
{
	using namespace pbd::lobby_set;
	const input_records words{{0x12ff, 0x34fe}, {0x40, 0x20}, true, {1, 2}};
	const sync_facts shown{9, 2, 11, 17, 7, 1, {22, 33, 44}, true};
	const std::array frames{encode_spectator_frame(words, true, shown)};
	const auto payload = encode_spectator_chunk(3, side::right, 15, frames, [](const auto& bytes)
		{
			return std::to_string(bytes.size());
		});
	pbd::test::check_bytes(serialize(payload),
		R"({"gameNumber":3,"side":"right","firstFrame":15,"frameCount":1,"encoding":"pbd-pad-v1",)"
		R"("data":"_jQCAAAAAAA","digest":"8",)"
		R"("pairedData":{"encoding":"pbd-paired-pad-v1","data":"_xIBAAAAAAD-NAIAAAAAAA","digest":"16"},)"
		R"("appliedData":{"encoding":"pbd-applied-pad-v1","data":"QAAAAAAAAAAgAAAAAAAAAA","digest":"16"},)"
		R"("syncFacts":{"encoding":"pbd-sync-facts-v1","definition":"pbd-peer-sync-v3",)"
		R"("data":"CQAAAAIAAAALAAAAEQAAAAcAAAABAAAAFgAAAAAAAAAhAAAAAAAAACwAAAAAAAAA","digest":"48"}})");
	const auto stock = encode_spectator_frame(words, false, shown);
	check(stock.raw[0][2] == 0 && stock.raw[1][2] == 0);
}

PBD_TEST(PbdLobbySetDriver, LocalPadsKeepTheirSlotAndSideAcrossBufferedChunks)
{
	for (const auto local : {side::left, side::right})
	{
		sample_document test(2, true, false, {}, [local](manifest& m)
			{
				m.local_side = local;
				m.left.custom_fields = true;
			});
		check(test.begin());
		// A late intro publishes a full chunk and then the last two buffered updates.
		for (std::uint32_t i = 0; i < 16; ++i)
			check(test.record(i, phase::vs));
		check(test.record(16, phase::character_intro));
		check(test.driver.publish_through(17, [](std::uint32_t)
			{
				return true;
			},
			[](std::uint32_t i)
			{
				return pbd::lobby_set::input_records{{static_cast<std::uint16_t>(0x1200 + i), static_cast<std::uint16_t>(0x3400 + i)},
					{0x40, 0x20}, true, {1, 2}};
			},
			[](std::uint32_t i)
			{
				return pbd::lobby_set::sync_facts{i, 0, 0x8000007b + i, 17, 7, 0, {11, 22, 33}, true};
			}));
		const auto tail = test.read(3);
		check(is(tail.find("type"), "confirmed_inputs") && tail.find("firstFrame")->text == "15" && tail.find("frameCount")->text == "2");
		const std::vector<std::uint8_t> left{15, 0x12, 1, 0, 0, 0, 0, 0, 16, 0x12, 1, 0, 0, 0, 0, 0};
		const std::vector<std::uint8_t> right{15, 0x34, 2, 0, 0, 0, 0, 0, 16, 0x34, 2, 0, 0, 0, 0, 0};
		const std::vector<std::uint8_t> paired{15, 0x12, 1, 0, 0, 0, 0, 0, 15, 0x34, 2, 0, 0, 0, 0, 0,
			16, 0x12, 1, 0, 0, 0, 0, 0, 16, 0x34, 2, 0, 0, 0, 0, 0};
		using pbd::base64::alphabet;
		check(tail.find("data")->text == pbd::base64::encode(local == side::left ? left : right, alphabet::url));
		check(tail.find("pairedData")->find("data")->text == pbd::base64::encode(paired, alphabet::url));
	}
}

PBD_TEST(PbdLobbySetDriver, ConfirmedSelectionInputIsSentBeforeTheRoundWitness)
{
	// Confirmed selection reaches the stream before the round witness; a natural continuation keeps the same origin law.
	sample_document test(2, true);
	check(test.begin(true, true, true));
	const auto prepared = test.read(1);
	const auto* start = prepared.find("start");
	check(is(prepared.find("type"), "game_preparing") && !prepared.find("stageId"));
	check(start && start->find("roundWitnessRequired")->truth && !start->find("nativeRound"));
	check(is(start->find("kind"), "clean_character_select") && start->find("originBoundary")->text == "0");
	auto actual = applied(32, 12, 32);
	for (std::uint32_t i = 0; i < 14; ++i)
		check(test.record(i, phase::vs, 0, 0, winner::none, actual));
	check(test.publish(14) && test.events.last_event() == 1);
	check(test.record(14, phase::vs, 0, 0, winner::none, actual));
	check(test.publish(15) && test.events.last_event() == 2);
	for (std::uint32_t i = 15; i < 29; ++i)
		check(test.record(i, phase::vs, 0, 0, winner::none, actual));
	check(test.publish(29) && test.events.last_event() == 2);
	check(test.record(29, phase::character_intro, 0, 0, winner::none, actual));
	check(test.publish(30) && test.events.last_event() == 3);
	const auto prefix = test.read(2);
	check(is(prefix.find("type"), "confirmed_inputs") && prefix.find("firstFrame")->text == "0" &&
		  prefix.find("frameCount")->text == "15" && prefix.find("syncFacts") && prefix.find("appliedData"));
	const auto second = test.read(3);
	check(is(second.find("type"), "confirmed_inputs") && second.find("firstFrame")->text == "15" &&
		  second.find("frameCount")->text == "15" && second.find("syncFacts") && second.find("appliedData"));
	actual.pending_phase = 4;
	actual.round_ordinal = 1;
	actual.round_random = {0x1234, 0xabcd};
	actual.round_verified = true;
	test.driver.throw_break({{3, 2}, false});
	for (std::uint32_t won = 1, boundary = 30; won <= 3; ++won)
	{
		check(test.record(boundary++, phase::round_intro, won - 1, 0, winner::none, actual));
		check(test.record(boundary++, phase::fight, won - 1, 0, winner::none, actual));
		check(test.record(boundary++, phase::round_result, won, 0, winner::none, actual));
	}
	check(test.record(39, phase::match_end, 3, 0, winner::left, actual));
	check(test.publish(39));
	const auto started = test.read(4);
	check(started.find("start")->find("inputPolicy")->find("throwBreakLookahead")->find("left")->text == "3");
	check(is(started.find("type"), "game_started") && started.find("start")->find("nativeRound") &&
		  started.find("start")->find("roundWitnessRequired")->truth);
	check(test.events.last_event() == 7 && test.driver.sealed_game()->games.left == 1);
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	check(test.driver.continue_game(next, 39, 0x800000b4));
	const auto natural = test.read(9);
	check(!natural.find("start")->find("inputPolicy")->find("throwBreakLookahead"), "a rematch cannot promise the old L");
	check(is(natural.find("type"), "game_preparing") && natural.find("gameNumber")->text == "2" &&
		  is(natural.find("start")->find("kind"), "natural_vs") &&
		  natural.find("start")->find("originBoundary")->text == "39");
	for (std::uint32_t i = 39; i < 69; ++i)
		check(test.record(i, phase::vs));
	check(test.publish(69) && test.events.last_event() == 11);
	check(test.read(10).find("firstFrame")->text == "0" && test.read(10).find("gameNumber")->text == "2");
	check(test.read(11).find("firstFrame")->text == "15" && test.read(11).find("gameNumber")->text == "2");
	test.driver.throw_break({{1, 2}, false});
	check(test.record(69, phase::character_intro, 0, 0, winner::none, actual));
	check(test.record(70, phase::round_intro, 0, 0, winner::none, actual));
	check(test.publish(71));
	const auto rematch = test.read(12);
	check(rematch.find("start")->find("inputPolicy")->find("throwBreakLookahead")->find("left")->text == "1");
}

// The round call is what a watcher's game starts from: without it this game has no stream, and the players play on.
PBD_TEST(PbdLobbySetDriver, ARoundWithoutItsWitnessEndsThatGamesStreamAlone)
{
	sample_document test(2, true);
	check(test.begin(true, true, true));
	for (std::uint32_t i = 0; i < 48; ++i)
		check(test.record(i, phase::vs));
	check(test.publish(48) && test.events.last_event() == 4 && test.stream_ended.empty());
	test.driver.throw_break({{2, 1}, false});
	check(test.record(48, phase::character_intro));
	for (std::uint32_t won = 1, boundary = 49; won <= 3; ++won)
	{
		check(test.record(boundary++, phase::round_intro, won - 1, 0));
		check(test.record(boundary++, phase::fight, won - 1, 0));
		check(test.record(boundary++, phase::round_result, won, 0));
	}
	check(test.record(58, phase::match_end, 3, 0, winner::left));
	check(test.publish(58) && test.driver.complete() && test.driver.healthy());
	check(test.stream_ended == "the round call and its random words could not be read");
	const auto started = test.read(5);
	check(is(started.find("type"), "game_started") && !started.find("start")->find("nativeRound"));
	const auto* rule = started.find("start")->find("inputPolicy")->find("throwBreakLookahead");
	check(rule && rule->find("version")->text == "3" && rule->find("left")->text == "2" && rule->find("right")->text == "1");
	check(is(test.read(6).find("type"), "game_result") && is(test.read(7).find("type"), "between_games_ready"));
	check(test.events.last_event() == 7);
	// The next game has its own stream.
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	check(test.driver.continue_game(next, 58, 0x800000b5));
	for (std::uint32_t i = 58; i < 88; ++i)
		check(test.record(i, phase::vs));
	check(test.publish(88) && test.events.last_event() == 11);
	check(is(test.read(11).find("type"), "confirmed_inputs") && test.read(10).find("firstFrame")->text == "0");
}

PBD_TEST(PbdLobbySetDriver, TwoSlowLoadsKeepStreamingButCannotGrowTheUnsentSelection)
{
	for (const bool live : {true, false})
	{
		sample_document test(2, true);
		pbd::lobby_set::clean_start start{123, 7, std::string(64, 'b'), "NPUB30009", true};
		start.exit_gate = true;
		start.stream = live ? pbd::lobby_set::stream_start::from_selection : pbd::lobby_set::stream_start::round_call;
		check(test.driver.begin(0, 0x8000007b, std::move(start)));
		for (std::uint32_t i = 0; i < 9600; ++i)
		{
			check(test.record(i, phase::loading));
			check(test.driver.publish_through(i + 1, [](auto)
				{
					return true;
				},
				[](auto)
				{
					return pbd::lobby_set::input_records{{}, {}, true};
				},
				[](std::uint32_t at)
				{
					return pbd::lobby_set::sync_facts{at, 0, at, at < 4800 ? 8u : 12u, 7, 1, {}, true};
				}));
		}
		check(test.driver.healthy() && test.stream_ended.empty() == live);
		if (live)
			check(test.read(test.events.last_event()).find("firstFrame")->text == "9585");
	}
}

PBD_TEST(PbdLobbySetDriver, ASelectionPastItsTimeLimitEndsTheStreamAlone)
{
	sample_document test(2, true);
	check(test.begin(true, true, true));
	const auto limit = static_cast<std::uint32_t>(pbd::lobby_set::presentation_limit(test.events.identity()));
	for (std::uint32_t i = 0; i < limit + 30; ++i)
		check(test.record(i, phase::vs) && test.publish(i + 1));
	const auto sent = 1 + limit / pbd::lobby_set::confirmed_chunk_frames;
	check(test.driver.healthy() && test.events.last_event() == sent);
	check(test.stream_ended == "the time before the fight ran past what the stream holds");
	auto called = applied(17, 12, 32);
	called.pending_phase = 4;
	called.round_ordinal = 1;
	called.round_verified = true;
	check(test.record(limit + 30, phase::character_intro));
	check(test.record(limit + 31, phase::round_intro, 0, 0, winner::none, called));
	check(test.publish(limit + 32) && test.events.last_event() == sent + 1);
	check(is(test.read(sent + 1).find("type"), "game_started"));
}

// With nothing published, an unread menu state ends no game, and the result goes out once.
PBD_TEST(PbdLobbySetDriver, AnUnreadMenuStateEndsNoGame)
{
	const auto unread = [](pbd::lobby_set::driver& driver, std::uint32_t through, std::uint32_t mask)
	{
		return driver.publish_through(through, [](std::uint32_t)
			{
				return true;
			},
			[](std::uint32_t)
			{
				return pbd::lobby_set::input_records{{0x0040, 0x0020}, {0x0040, 0x0020}, true};
			},
			[mask](std::uint32_t boundary)
			{
				return pbd::lobby_set::sync_facts{
					boundary, 0, 0x8000007b + boundary, 17, boundary ? 7u : mask, 0, {11, 22, 33}, boundary != 0};
			});
	};
	const auto unpublished = [](manifest& m)
	{
		m.publish_confirmed_inputs = false;
	};
	sample_document test(1, false, false, {}, unpublished);
	check(test.begin());
	check(test.record(0, phase::vs));
	check(test.record(1, phase::character_intro));
	for (std::uint32_t won = 1, boundary = 2; won <= 3; ++won)
	{
		check(test.record(boundary++, phase::round_intro));
		check(test.record(boundary++, phase::fight));
		check(test.record(boundary++, phase::round_result, won));
	}
	check(test.record(11, phase::match_end, 3, 0, winner::left));
	check(unread(test.driver, 11, 0) && test.driver.complete() && test.driver.healthy());
	check(test.events.last_event() == 3 && is(test.read(2).find("type"), "game_result"));
	check(is(test.read(3).find("type"), "set_ended"));

	// Nor does a state that the two PCs compare: they count it as missing, and the watchers' stream ends.
	sample_document compared;
	check(compared.begin());
	check(compared.record(0, phase::vs));
	check(unread(compared.driver, 1, 7) && compared.driver.healthy());
	check(compared.stream_ended == "an update's state could not be read");
}

PBD_TEST(PbdLobbySetDriver, AnInputThatCannotBeReadBackEndsTheStreamAlone)
{
	sample_document test;
	check(test.begin());
	check(test.record(0, phase::vs));
	const bool published = test.driver.publish_through(1, [](std::uint32_t)
		{
			return true;
		},
		[](std::uint32_t)
		{
			return pbd::lobby_set::input_records{};
		},
		[](std::uint32_t boundary)
		{
			return pbd::lobby_set::sync_facts{boundary, 0, 0x8000007b, 17, 7, 0, {11, 22, 33}, true};
		});
	check(published && test.driver.healthy());
	check(test.stream_ended == "an update's inputs could not be read back");
}

PBD_TEST(PbdLobbySetDriver, ASetThatNeverPublishesGathersNoRows)
{
	sample_document test(1, false, false, {}, [](manifest& m)
		{
			m.publish_confirmed_inputs = false;
		});
	check(test.begin());
	check(test.record(0, phase::vs));
	std::uint32_t read = 0;
	check(test.driver.publish_through(1, [](std::uint32_t)
		{
			return true;
		},
		[&](std::uint32_t)
		{
			++read;
			return pbd::lobby_set::input_records{};
		},
		[&](std::uint32_t)
		{
			++read;
			return pbd::lobby_set::sync_facts{};
		}));
	check(!read && test.driver.healthy() && test.stream_ended.empty());
}

// Inputs that cannot be queued end the stream; the events that decide the set still go out, in order.
PBD_TEST(PbdLobbySetDriver, InputsThatCannotBeQueuedEndTheStreamAlone)
{
	for (const bool verified : {true, false})
	{
		sample_document test(1, true);
		check(test.begin(true, true, true));
		for (std::uint32_t i = 0; i < 15; ++i)
			check(test.record(i, phase::vs));
		// A file in the event's place keeps it from being written.
		const auto blocked = test.directory / "set-event-2.json";
		std::ofstream(blocked) << "taken";
		check(test.publish(15) && test.driver.healthy());
		check(test.stream_ended == "its inputs could not be queued");
		std::filesystem::remove(blocked);
		auto called = applied(17, 12, 32);
		called.pending_phase = 4;
		called.round_ordinal = 1;
		called.round_verified = true;
		check(test.record(15, phase::character_intro));
		// The stream has ended, so nothing more is read for it.
		std::uint32_t read = 0;
		check(test.driver.publish_through(16, [](std::uint32_t)
			{
				return true;
			},
			[&](std::uint32_t)
			{
				++read;
				return pbd::lobby_set::input_records{};
			},
			[&](std::uint32_t)
			{
				++read;
				return pbd::lobby_set::sync_facts{};
			}));
		check(!read, "an ended stream still asked for an update's inputs");
		for (std::uint32_t won = 1, boundary = 16; won <= 3; ++won)
		{
			check(test.record(boundary++, phase::round_intro, won - 1, 0, winner::none, called));
			check(test.record(boundary++, phase::fight, won - 1, 0, winner::none, called));
			check(test.record(boundary++, phase::round_result, won, 0, winner::none, called));
		}
		if (verified)
		{
			check(test.record(25, phase::match_end, 3, 0, winner::left, called));
			check(test.publish(25) && test.driver.complete() && test.events.last_event() == 4);
			check(is(test.read(2).find("type"), "game_started") && is(test.read(3).find("type"), "game_result"));
			check(is(test.read(4).find("type"), "set_ended"));
			continue;
		}
		// A result that the rounds contradict is still not reported.
		check(test.record(25, phase::match_end, 3, 0, winner::right, called));
		check(!test.publish(25) && test.events.last_event() == 3);
		check(is(test.read(3).find("code"), "native_result_unverified"));
	}
}

PBD_TEST(PbdLobbySetDriver, AChunkThatCannotBeBuiltEndsTheStreamAlone)
{
	sample_document test(1, true);
	check(test.begin(true, true, true));
	test.digest_fails = true;
	for (std::uint32_t i = 0; i < 15; ++i)
		check(test.record(i, phase::vs));
	check(test.publish(15) && test.driver.healthy());
	check(test.stream_ended == "its data could not be prepared");
	auto called = applied(17, 12, 32);
	called.pending_phase = 4;
	called.round_ordinal = 1;
	called.round_verified = true;
	check(test.record(15, phase::character_intro));
	for (std::uint32_t won = 1, boundary = 16; won <= 3; ++won)
	{
		check(test.record(boundary++, phase::round_intro, won - 1, 0, winner::none, called));
		check(test.record(boundary++, phase::fight, won - 1, 0, winner::none, called));
		check(test.record(boundary++, phase::round_result, won, 0, winner::none, called));
	}
	check(test.record(25, phase::match_end, 3, 0, winner::left, called));
	check(test.publish(25) && test.driver.complete() && test.events.last_event() == 4);
	check(is(test.read(2).find("type"), "game_started") && is(test.read(3).find("type"), "game_result"));
}

// A round or an end whose counts could not be read leaves the set playing. Later observations score the round, the confirmed
// rounds stand in for the end's read, and a round that no observation ever read gets no result.
PBD_TEST(PbdLobbySetDriver, AnUnreadableResultWaitsForLaterEvidenceAndNeverNamesAWinnerWithoutIt)
{
	for (const bool readable_later : {true, false})
	{
		sample_document test;
		check(test.begin());
		check(test.record(0, phase::vs) && test.record(1, phase::character_intro));
		const auto unread = [&](std::uint32_t boundary, phase value)
		{
			pbd::match_recording::observation o;
			o.boundary = boundary;
			o.native_phase = value;
			o.phase_verified = true;
			return test.driver.record(o, applied(17, 12, 32));
		};
		std::uint32_t boundary = 2;
		for (std::uint32_t won = 1; won <= 3; ++won)
		{
			check(test.record(boundary++, phase::round_intro, won - 1));
			check(test.record(boundary++, phase::fight, won - 1));
			check(unread(boundary++, phase::round_result));
			check(readable_later ? test.record(boundary++, phase::round_result, won) : won < 3 || unread(boundary++, phase::round_result));
			check(test.publish(boundary) && test.driver.healthy());
		}
		check(unread(boundary, phase::match_end));
		if (readable_later)
		{
			check(test.publish(boundary) && test.driver.complete() && test.driver.sealed_game());
			check(is(test.read(3).find("winner"), "left"));
			continue;
		}
		check(!test.publish(boundary) && !test.driver.sealed_game());
		check(test.driver.last_refusal()->reason == refusal::result_unverified);
	}
}

PBD_TEST(PbdLobbySetDriver, TheStartAgreesOnOptionsAndTheCharacterRule)
{
	// No truncation/mask of the existing options agreement.
	constexpr u32 options = 0x12345678u;
	check(pbd::lobby_set::start_policy_digest(options, false) == 0x20641ee8u && pbd::lobby_set::start_policy_digest(options, true) == 0xdd5611a8u,
		"both PCs compare the digest, so its values never change");
	check(pbd::lobby_set::start_policy_digest(options, false) != pbd::lobby_set::start_policy_digest(options, true));
	for (u32 bit = 0; bit < 32; ++bit)
		check(pbd::lobby_set::start_policy_digest(options, false) != pbd::lobby_set::start_policy_digest(options ^ (1u << bit), false));
	{
		sample_document f;
		check(f.begin());
		check(f.record(0, phase::vs));
		check(f.record(1, phase::character_intro));
		check(f.publish(2));
		const auto start = f.read(1);
		const auto* policy = start.find("start")->find("inputPolicy");
		check(policy && policy->find("keyedDraws") && policy->find("keyedDraws")->kind == json_kind::boolean);
		check(!policy->find("keyedDraws")->truth);
		check(policy->find("banJinpachi") && !policy->find("banJinpachi")->truth);
	}
	sample_document banned(1, false, true);
	check(banned.begin(true, false, false, true));
	check(banned.record(0, phase::vs));
	check(banned.record(1, phase::character_intro));
	check(banned.publish(2));
	check(banned.read(1).find("start")->find("inputPolicy")->find("banJinpachi")->truth);
	sample_document mismatch(1, false, true);
	check(!mismatch.begin());
	check(is(mismatch.read(1).find("code"), "start_character_rule_mismatch"));
	sample_document bad_pick(1, true, true);
	check(bad_pick.begin(true, false, false, true));
	check(bad_pick.record(0, phase::vs));
	check(bad_pick.record(1, phase::character_intro, 0, 0, winner::none, applied(17, 81, 32)));
	check(!bad_pick.publish(2));
	check(is(bad_pick.read(bad_pick.events.last_event()).find("code"), "applied_character_rule_mismatch"));
}

PBD_TEST(PbdLobbySetDriver, DelayedPublicationClassifiesReloadsAndExitsInConfirmedOrder)
{
	for (const bool short_result : {true, false})
	{
		sample_document test;
		lifecycle recorder;
		check(test.begin() && recorder.begin(1, 0, 123, 3, true).refused == refusal::none);
		std::vector<observation> queued;
		const auto queue = [&](u32 scene, u32 pending, u32 left)
		{
			observation o{};
			o.boundary = static_cast<u32>(queued.size());
			o.result_verified = true;
			o.score_left = left;
			o.battle(scene, pending);
			queued.push_back(o);
			auto picks = applied(17, 12, 32);
			picks.pending_phase = pending;
			check(test.driver.record(o, picks));
		};
		queued.push_back({0, phase::vs, true});
		check(test.driver.record(queued.front(), {}));
		queue(17, 2, 0);
		for (u32 won = 1; won <= 3; ++won)
		{
			queue(17, 4, won - 1);
			queue(17, 5, won - 1);
			if (won == 2)
			{
				while (queued.size() <= 110)
					queue(17, 5, 1);
				check(test.publish(111));
			}
			queue(17, 6, won);
			if (!short_result)
			{
				queue(17, 8, won);
				queue(17, 9, won);
				queue(17, won == 3 ? 10u : 12u, won);
			}
			queue(won == 3 ? 17u : 16u, 37, won);
			if (won < 3)
				queue(16, 0, won);
		}
		const auto end = static_cast<u32>(queued.size());
		check(test.record(end, phase::match_end, 3, 0, winner::left));
		check(test.publish(end) && test.driver.complete() && test.driver.sealed_game());
		for (const auto& o : queued)
			check(recorder.observe(o).refused == refusal::none);
		check(recorder.observe({end, phase::match_end, true, false, true, 3, 0, winner::left}).refused == refusal::none && recorder.complete());
	}
	for (const u32 pending : {37u, 0x106u})
	{
		sample_document test;
		check(test.begin() && test.record(0, phase::vs) && test.record(1, phase::character_intro));
		check(test.record(2, phase::round_intro) && test.record(3, phase::fight));
		check(test.record(4, phase::round_result, 1));
		observation replacement{};
		replacement.boundary = 4;
		replacement.battle(16, pending);
		check(test.driver.record(replacement, {}) && test.publish(5) && !test.driver.healthy());
		check(test.driver.result_refusal() == refusal::phase_unverified);
	}
}

PBD_TEST(PbdLobbySetDriver, RoundsFollowTheReloadsAndTheEndOfAMatch)
{
	// Reload and terminal paths seen in two-PC play: 6/8/9/12 -> scene16/37 -> next round, or 6/8/9/10 -> scene17/37 -> exit.
	lifecycle rounds;
	check(rounds.begin(1, 0, 123, 3, true).refused == refusal::none);
	const auto observe = [&](std::uint32_t boundary, std::uint32_t scene, std::uint32_t pending, std::uint32_t left = 0)
	{
		const auto native = classify(scene, pending, rounds.round_closed(), rounds.match_decided());
		observation o;
		o.boundary = boundary;
		o.native_phase = native.value;
		o.phase_verified = native.verified;
		o.result_verified = true;
		o.score_left = left;
		return rounds.observe(o);
	};
	check(observe(0, 8, 0).refused == refusal::none);
	check(observe(1, 17, 2).refused == refusal::none);
	check(observe(2, 17, 4).values[0].type == kind::round_start);
	check(observe(3, 17, 5).values[0].type == kind::round_fight);
	check(observe(4, 17, 6, 1).values[0].type == kind::round_end);
	check(observe(5, 17, 12, 1).refused == refusal::none);
	const auto reload = observe(6, 16, 37, 1);
	check(reload.refused == refusal::none && reload.count == 0 && rounds.round_closed());
	const auto next = observe(7, 17, 4, 1);
	check(next.refused == refusal::none && next.count == 1 && next.values[0].type == kind::round_start && next.values[0].round == 2);
	check(observe(8, 17, 5, 1).refused == refusal::none);
	check(!classify(16, 37, false).verified && !classify(17, 37, true).verified);
	check(!classify(17, 37, false, true).verified);
	check(observe(9, 17, 6, 2).refused == refusal::none && !rounds.match_decided());
	check(observe(10, 16, 37, 2).refused == refusal::none);
	check(observe(11, 17, 4, 2).values[0].round == 3);
	check(observe(12, 17, 5, 2).refused == refusal::none);
	check(observe(13, 17, 6, 3).refused == refusal::none && rounds.match_decided());
	check(observe(14, 17, 10, 3).refused == refusal::none);
	const auto terminal = observe(15, 17, 37, 3);
	check(terminal.refused == refusal::none && terminal.count == 0 && !rounds.complete());
	observation end;
	end.boundary = 16;
	end.native_phase = phase::match_end;
	end.phase_verified = true;
	end.result_verified = true;
	end.score_left = 3;
	end.outcome = winner::left;
	const auto ended = rounds.observe(end);
	check(ended.refused == refusal::none && ended.count == 1 && ended.values[0].type == kind::match_end && rounds.complete());
	for (const std::uint32_t pending : {13u, 36u, 38u, 39u, 0xffffffffu})
		check(!classify(16, pending, true, true).verified && !classify(17, pending, true, true).verified);
}

PBD_TEST(PbdLobbySetDriver, AMenuCommandIsAppliedOnceItsOwnPanelShows)
{
	const auto published = pbd::game_overlay::parse("PBD-MENU-1\ngeneration=8\nvisible=1\nkind=post_set\ncommand=12\nclose=0\ntitle=Results\n");
	check(published.value && published.value->command_serial == 12 && published.value->kind == pbd::game_overlay::panel_kind::post_set);
	check(!pbd::game_overlay::parse("PBD-MENU-1\ngeneration=8\nvisible=0\ncommand=12\ncommand=13\n").value);
	command menu;
	menu.serial = 12;
	menu.kind = command_kind::show_post_set;
	pbd::game_overlay::snapshot panel;
	panel.generation = 8;
	panel.command_serial = menu.serial;
	panel.visible = true;
	panel.close_on_action = false;
	panel.kind = pbd::game_overlay::panel_kind::post_set;
	panel.title = "Results";
	panel.subtitle = "Any translated display text";
	check(pbd::lobby_set::menu_applied(menu, 7, panel));
	check(pbd::lobby_set::menu_applied(menu, 7, *published.value));
	check(!pbd::lobby_set::menu_applied(menu, 8, panel));
	panel.command_serial--;
	check(!pbd::lobby_set::menu_applied(menu, 7, panel));
	panel.command_serial = menu.serial;
	panel.close_on_action = true;
	check(!pbd::lobby_set::menu_applied(menu, 7, panel));
	panel.close_on_action = false;
	menu.kind = command_kind::choice_rejected;
	check(!pbd::lobby_set::menu_applied(menu, 7, panel));
	panel.kind = pbd::game_overlay::panel_kind::choice_rejected;
	menu.reason = "Different from the displayed subtitle";
	check(pbd::lobby_set::menu_applied(menu, 7, panel));
	menu.kind = command_kind::end_set;
	panel.kind = pbd::game_overlay::panel_kind::set_ended;
	check(!pbd::lobby_set::menu_applied(menu, 7, panel));
	panel.visible = false;
	check(pbd::lobby_set::menu_applied(menu, 7, panel));
}

PBD_TEST(PbdLobbySetDriver, PadWordsAreRecordedLowByteFirst)
{
	check((pbd::lobby_set::pad_record(0x1234) == std::array<std::uint8_t, 8>{0x34, 0x12, 0, 0, 0, 0, 0, 0}));
	check(pbd::base64::encode(pbd::lobby_set::pad_record(0x1234), pbd::base64::alphabet::url) == "NBIAAAAAAAA");
}

PBD_TEST(PbdLobbySetDriver, AnUnverifiedStartIsRefused)
{
	// The lobby requested a fresh set but the game could not verify its starting state.
	sample_document test;
	check(!test.begin(false));
	check(!test.driver.healthy());
	const auto event = test.read(1);
	check(is(event.find("type"), "contract_error"));
	check(is(event.find("code"), "clean_start_unverified"));
	check(test.events.last_command() == 0);
}

PBD_TEST(PbdLobbySetDriver, OnlyTheAgreedStageAndBothAgreedFightersCanStartAFixedGame)
{
	// After the VS screen the game loaded a different stage, left pick or right pick.
	// The introduction may still be predicted. Only the confirmed readback can invalidate the agreement.
	for (const auto& loaded : {applied(18, 12, 32), applied(17, 13, 32), applied(17, 12, 33)})
	{
		sample_document test;
		check(test.begin());
		check(test.record(0, phase::vs));
		check(test.record(1, phase::character_intro, 0, 0, winner::none, loaded));
		check(test.publish(1));
		check(test.events.last_event() == 0);
		check(!test.publish(2));
		check(is(test.read(1).find("code"), "applied_selection_mismatch"));
	}
}

PBD_TEST(PbdLobbySetDriver, TheConfirmedResultReplacesAnEarlierPrediction)
{
	sample_document test;
	check(test.begin());
	check(test.record(0, phase::vs));
	check(test.record(1, phase::character_intro));
	check(test.record(2, phase::round_intro));
	check(test.record(3, phase::fight));
	check(test.record(4, phase::round_result, 1));
	check(test.record(5, phase::round_intro));
	check(test.record(6, phase::fight));
	check(test.record(7, phase::round_result, 2));
	check(test.record(8, phase::round_intro));
	check(test.record(9, phase::fight));
	check(test.record(10, phase::round_result, 3, 1));
	check(test.record(11, phase::match_end, 3, 1, winner::right));
	check(test.publish(10));
	check(test.events.last_event() == 1);
	check(test.record(10, phase::round_result, 3, 0));
	check(test.record(11, phase::match_end, 3, 0, winner::left));
	check(test.publish(11));
	check(test.driver.complete());
	check(test.events.last_event() == 4);
	const auto inputs = test.read(2), result = test.read(3), ended = test.read(4), started = test.read(1);
	check(is(inputs.find("type"), "confirmed_inputs") && is(inputs.find("side"), "left"));
	check(is(result.find("type"), "game_result") && is(result.find("winner"), "left"));
	check(inputs.find("firstFrame")->text == "0" && inputs.find("frameCount")->text == "11" && result.find("finalFrame")->text == "11");
	check(is(inputs.find("pairedData")->find("encoding"), "pbd-paired-pad-v1"));
	check(is(inputs.find("appliedData")->find("encoding"), "pbd-applied-pad-v1"));
	check(is(inputs.find("syncFacts")->find("encoding"), "pbd-sync-facts-v1"));
	check(is(inputs.find("syncFacts")->find("definition"), "pbd-peer-sync-v3"));
	check(started.find("start")->find("originBoundary")->text == "0");
	check(is(started.find("start")->find("kind"), "clean_character_select"));
	check(is(started.find("start")->find("pairedEncoding"), "pbd-paired-pad-v1"));
	check(is(started.find("start")->find("appliedEncoding"), "pbd-applied-pad-v1"));
	check(is(ended.find("type"), "set_ended"));
	check(started.find("cleanStart")->find("seed")->text == "123" && started.find("cleanStart")->find("generation")->text == "7");
	check(!started.find("cleanStart")->find("checkpointSha256"));
	check(test.events.last_command() == 0);
}

PBD_TEST(PbdLobbySetDriver, AConfirmedFrameWithoutItsPhaseIsRefused)
{
	// Synthetic ordering fault. The driver is asked to publish past the VS frame before the next observation exists.
	sample_document test;
	check(test.begin());
	check(test.record(0, phase::vs));
	check(test.publish(1));
	check(!test.publish(2));
	check(is(test.read(1).find("code"), "confirmed_phase_missing"));
}

PBD_TEST(PbdLobbySetDriver, AStreamStatusCommandIsAcknowledged)
{
	sample_document test;
	check(test.begin());
	command status;
	status.kind = command_kind::stream_status;
	status.serial = 1;
	status.status = "paused_slow";
	check(test.driver.apply_stream_status(status));
	check(test.events.last_command() == 1);
	check(is(test.read(1).find("type"), "command_applied"));
	check(test.driver.active());
}

PBD_TEST(PbdLobbySetDriver, TheFramesAwaitingConfirmationAreBounded)
{
	sample_document test;
	check(test.begin());
	for (std::uint32_t i = 0; i < 4096; ++i)
		check(test.record(i, phase::loading));
	check(!test.record(4096, phase::loading));
	check(is(test.read(1).find("code"), "confirmation_window_exceeded"));
}

PBD_TEST(PbdLobbySetDriver, TheGameStartWaitsForTheRoundWitness)
{
	sample_document test;
	check(test.begin(true, true));
	check(test.record(0, phase::vs));
	check(test.record(1, phase::character_intro));
	check(test.publish(2));
	check(!std::filesystem::exists(test.directory / "set-event-1.json"));
	auto actual = applied(17, 12, 32);
	actual.pending_phase = 4;
	actual.round_ordinal = 1;
	actual.round_random = {0x1234, 0xabcd};
	actual.round_verified = true;
	check(test.record(2, phase::round_intro, 0, 0, winner::none, actual));
	check(test.publish(3));
	const auto started = test.read(1);
	const auto* round = started.find("start")->find("nativeRound");
	check(is(started.find("type"), "game_started") && round);
	check(is(round->find("encoding"), "pbd-native-round-start-v1"));
	check(round->find("pendingPhase")->text == "4" && round->find("roundOrdinal")->text == "1");
	check(round->find("randomWords")->items[0].text == "4660" && round->find("randomWords")->items[1].text == "43981");
}

PBD_TEST(PbdLobbySetDriver, AFirstRoundWithoutItsWitnessStartsAGameWithNoStream)
{
	sample_document test;
	check(test.begin(true, true));
	check(test.record(0, phase::vs));
	check(test.record(1, phase::character_intro));
	check(test.record(2, phase::round_intro));
	check(test.publish(3) && test.driver.healthy() && !test.stream_ended.empty());
	check(test.events.last_event() == 1);
	const auto started = test.read(1);
	check(is(started.find("type"), "game_started") && !started.find("start")->find("nativeRound"));
}

PBD_TEST(PbdLobbySetDriver, ADeliberateQuitGivesUpTheSeatWithItsCause)
{
	// A deliberate quit gives up the seat with its cause, after the facts already published.
	sample_document test;
	check(test.begin());
	check(test.record(0, phase::vs));
	check(test.record(1, phase::character_intro));
	check(test.publish(2));
	check(test.driver.leave_seat("start_select"));
	check(test.events.last_event() == 2);
	const auto left = test.read(2);
	check(is(left.find("type"), "leave") && is(left.find("action"), "leave_seat"));
	check(is(left.find("cause"), "start_select"));
}

PBD_TEST(PbdLobbySetDriver, LeavingWhileWaitingForThePeerIsItsOwnEvent)
{
	// Leaving while waiting for the other PC's game is its own event (no result), with no cause, before or after the start.
	sample_document test;
	check(test.driver.leave_peer_wait());
	check(test.events.last_event() == 1);
	const auto left = test.read(1);
	check(is(left.find("type"), "leave") && is(left.find("action"), "peer_wait") && !left.find("cause"));
}

PBD_TEST(PbdLobbySetDriver, ARefusedSetNeverBecomesAForfeit)
{
	// A refused set never turns into a forfeit.
	sample_document test;
	check(!test.begin(false));
	check(!test.driver.leave_seat("window_closed"));
	check(!test.driver.leave_peer_wait());
	check(test.events.last_event() == 1 && is(test.read(1).find("type"), "contract_error"));
}

PBD_TEST(PbdLobbySetDriver, AnUnknownCauseOfLeavingIsRefused)
{
	// The set ended without a recognized reason. Neither player can be charged with a forfeit from that alone.
	// The cause is a closed vocabulary: anything else poisons the channel instead of publishing.
	sample_document test;
	check(test.begin());
	check(!test.driver.leave_seat("peer_lost"));
	check(!test.driver.healthy() && test.events.last_event() == 0);
}

PBD_TEST(PbdLobbySetDriver, ABlockedResultOrReadyRecordDelaysTheSameContinuation)
{
	for (const auto serial : {3u, 4u})
	{
		sample_document test(2, true);
		check(test.begin());
		const auto blocked = test.directory / ("set-event-" + std::to_string(serial) + ".json");
		std::ofstream(blocked) << "another session";
		test.won_game();
		command next;
		next.kind = command_kind::continue_game;
		next.serial = 1;
		next.game_number = 2;
		next.games.left = 1;
		check(test.events.ending_pending() && !test.driver.sealed_game() && !test.driver.leave_seat("stop_request"));
		check(!test.driver.continue_game(next, 11, 0x80000086) && !test.events.last_command());
		check(read_text(blocked).value == "another session");
		check(std::filesystem::remove(blocked));
		check(test.events.flush() && test.events.flush() && test.driver.sealed_game());
		const auto result = test.read(3);
		check(is(result.find("type"), "game_result") && is(result.find("setId"), "set-test") && is(result.find("winner"), "left"));
		check(result.find("serial")->text == "3" && result.find("gameNumber")->text == "1" && result.find("finalFrame")->text == "11");
		check(result.find("leftCharacterRow")->text == "12" && result.find("rightCharacterRow")->text == "32" && result.find("stageId")->text == "17");
		check(is(test.read(4).find("type"), "between_games_ready") && test.events.last_event() == 4);
		check(test.driver.continue_game(next, 11, 0x80000086) && test.events.last_command() == 1);
		check(is(test.read(5).find("type"), "command_applied") && test.events.last_event() == 5);
	}
}

PBD_TEST(PbdLobbySetDriver, PollingReleasesTheSameCommandOnlyAfterBothEndingRecords)
{
	sample_document test(2, true);
	check(test.begin());
	const auto blocked = test.directory / "set-event-1.json";
	std::ofstream(blocked) << "taken";
	test.won_game();
	std::ofstream(test.directory / "set-command-1.json")
		<< R"({"schema":"pbd-set-contract-2","serial":1,"sessionId":"session-test","setId":"set-test","type":"continue_game","gameNumber":2,"score":{"left":1,"right":0}})";
	check(test.events.next_command(1).error == "unavailable" && test.events.last_command() == 0);
	check(std::filesystem::remove(blocked));
	for (unsigned serial = 1; serial <= 3; ++serial)
	{
		check(test.events.next_command(1).error == "unavailable" && !test.driver.sealed_game());
		check(test.read(serial).find("serial")->text == std::to_string(serial));
	}
	const auto next = test.events.next_command(1);
	check(next.value && next.value->serial == 1 && test.driver.sealed_game());
	check(is(test.read(4).find("type"), "between_games_ready"));
	check(test.driver.continue_game(*next.value, 11, 0x80000086) && test.events.last_command() == 1);
}

PBD_TEST(PbdLobbySetDriver, DisplayAcknowledgementsCannotFillTheSpaceForTheResult)
{
	sample_document test;
	check(test.begin());
	std::ofstream(test.directory / "set-event-1.json") << "taken";
	win_rounds(test.driver);
	check(test.publish(11) && test.events.retrying());
	command display;
	display.kind = command_kind::vs_cards;
	for (display.serial = 1; test.events.try_acknowledge(display); ++display.serial)
		check(display.serial < pbd::numbered_files::queued_files);
	const auto before = test.events.last_event();
	check(before > 1 && before < pbd::numbered_files::queued_files);
	check(test.record(11, phase::match_end, 3, 0, winner::left) && test.publish(11));
	check(test.driver.complete() && test.driver.healthy() && test.events.ending_pending());
	check(test.events.last_event() == before + 2 && !std::filesystem::exists(test.directory / "set-event-2.json"));
}

PBD_TEST(PbdLobbySetDriver, ShutdownPublishesARecoveredResultOnceEvenAfterTheLastOwnerPoll)
{
	for (const bool threaded : {false, true})
	{
		const pbd::test::temporary_directory folder;
		const auto blocked = folder.path / "set-event-3.json";
		std::ofstream(blocked) << "occupied";
		{
			channel events(folder.path, identity(), threaded);
			pbd::lobby_set::driver driver(events, [](const auto&)
				{
					return std::string(64, 'a');
				});
			check(driver.begin(0, 0x8000007b, {123, 7, std::string(64, 'b'), "NPUB30009", true}));
			win_game(driver);
			check(events.ending_pending() && !driver.sealed_game() && events.last_event() == 4);
			check(std::filesystem::remove(blocked));
		}
		const auto result = read_text(blocked);
		const auto terminal = read_text(folder.path / "set-event-4.json");
		check(result.value && result.value->find("game_result") != std::string::npos);
		check(terminal.value && terminal.value->find("set_ended") != std::string::npos);
		check(!std::filesystem::exists(folder.path / "set-event-5.json"));
	}
}

PBD_TEST(PbdLobbySetDriver, AConflictingEndingIsNeverQueuedBehindABlockedStart)
{
	sample_document test;
	check(test.begin());
	const auto blocked = test.directory / "set-event-1.json";
	std::ofstream(blocked) << "occupied";
	win_rounds(test.driver);
	check(test.record(11, phase::match_end, 3, 0, winner::right));
	check(!test.publish(11) && !test.driver.sealed_game() && !test.events.ending_pending());
	check(std::filesystem::remove(blocked) && test.events.flush());
	check(is(test.read(1).find("type"), "game_started") && is(test.read(2).find("type"), "contract_error"));
	check(test.events.last_event() == 2);
}

PBD_TEST(PbdLobbySetDriver, ADrawnGameIsReplayedUnderItsOwnNumber)
{
	// A drawn game names no winner and does not count, even in a first-to-one set: the set goes on, and its replay keeps the
	// game number and the score. The replay then decides the set under that same number.
	sample_document test;
	check(test.begin());
	test.drawn_game();
	const auto result = test.read(4), ready = test.read(5);
	check(is(result.find("type"), "game_result") && is(result.find("outcome"), "draw"));
	check(result.find("winner") && result.find("winner")->kind == json_kind::null);
	check(result.find("gameNumber")->text == "1" && result.find("finalFrame")->text == "17");
	check(result.find("roundWins")->find("left")->text == "3" && result.find("roundWins")->find("right")->text == "3");
	check(is(ready.find("type"), "between_games_ready") && ready.find("gameNumber")->text == "1");
	const auto sealed = test.driver.sealed_game();
	check(sealed && sealed->game_number == 1 && sealed->outcome == winner::draw && !sealed->terminal);
	check(sealed->games.left == 0 && sealed->games.right == 0 && sealed->end_boundary == 17);
	command replay;
	replay.kind = command_kind::continue_game;
	replay.serial = 1;
	replay.game_number = 1;
	replay.replay = true;
	check(test.driver.continue_game(replay, 17, 0x8000008c));
	check(test.events.identity().game_number == 1 && test.events.last_command() == 1 && !test.driver.complete());
	check(is(test.read(6).find("type"), "command_applied"));
	check(test.record(17, phase::vs));
	check(test.record(18, phase::character_intro));
	for (std::uint32_t won = 1, boundary = 19; won <= 3; ++won)
	{
		check(test.record(boundary++, phase::round_intro));
		check(test.record(boundary++, phase::fight));
		check(test.record(boundary++, phase::round_result, won));
	}
	check(test.record(28, phase::match_end, 3, 0, winner::left));
	check(test.publish(28));
	const auto started = test.read(7), decided = test.read(9), ended = test.read(10);
	check(is(started.find("type"), "game_started") && started.find("gameNumber")->text == "1");
	check(is(started.find("start")->find("kind"), "natural_vs") && started.find("start")->find("originBoundary")->text == "17");
	check(is(decided.find("type"), "game_result") && is(decided.find("winner"), "left") && !decided.find("outcome"));
	check(decided.find("gameNumber")->text == "1");
	check(is(ended.find("type"), "set_ended") && ended.find("score")->find("left")->text == "1");
	check(test.driver.sealed_game()->terminal);
}

PBD_TEST(PbdLobbySetDriver, ADrawnGameDoesNotContinueToTheNextNumber)
{
	// After a draw the next game number is not a continuation: only the replay marker with the same number is.
	sample_document test;
	check(test.begin());
	test.drawn_game();
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	check(!test.driver.continue_game(next, 17, 0x8000008c));
	check(!test.driver.healthy());
	check(is(test.read(6).find("code"), "natural_continuation_unverified"));
	check(test.events.identity().game_number == 1 && test.events.last_command() == 0);
}

PBD_TEST(PbdLobbySetDriver, OnlyTheStreamCountsSegmentsFromTheNewGame)
{
	sample_document test(2);
	check(test.begin());
	test.won_game();
	check(!test.read(1).find("start")->find("segmentBase"));
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	check(test.driver.continue_game(next, 11, 0x8000008c, 250));
	check(test.record(11, phase::vs) && test.record(12, phase::character_intro));
	for (std::uint32_t i = 13; i < 26; ++i)
		check(test.record(i, phase::round_intro));
	check(test.driver.publish_through(26, [](auto)
		{
			return true;
		},
		[](auto)
		{
			return pbd::lobby_set::input_records{{64, 32}, {64, 32}, true};
		},
		[](std::uint32_t boundary)
		{
			return pbd::lobby_set::sync_facts{boundary, 256, 70, 17, 7, 0, {11, 22, 33}, true};
		}));
	const auto start = test.read(6);
	check(start.find("start")->find("segmentBase") && start.find("start")->find("segmentBase")->text == "234");
	const auto packet = test.read(7);
	const auto first = pbd::lobby_set::sync_record({11, 22, 70, 17, 7, 0, {11, 22, 33}, true});
	check(packet.find("syncFacts")->find("data")->text.starts_with(pbd::base64::encode(first, pbd::base64::alphabet::url)));
}

PBD_TEST(PbdLobbySetDriver, AFrameOutsideTheGamesSegmentRangeNeverWrapsIntoTheStream)
{
	for (const auto segment : {233u, 234u, 489u, 490u})
	{
		sample_document test(2);
		check(test.begin());
		test.won_game();
		command next;
		next.kind = command_kind::continue_game;
		next.serial = 1;
		next.game_number = 2;
		next.games = {1, 0};
		check(test.driver.continue_game(next, 11, 0x8000008c, 250));
		check(test.record(11, phase::vs));
		check(test.driver.publish_through(12, [](auto)
			{
				return true;
			},
			[](auto)
			{
				return pbd::lobby_set::input_records{{64, 32}, {64, 32}, true};
			},
			[segment](std::uint32_t boundary)
			{
				return pbd::lobby_set::sync_facts{boundary, segment, 70, 17, 7, 0, {11, 22, 33}, true};
			}));
		check(test.driver.healthy());
		check(test.stream_ended.empty() == (segment >= 234 && segment <= 489));
	}
}

PBD_TEST(PbdLobbySetDriver, ADecidedGameContinuesWithTheNextNumberAndItsScore)
{
	// A decided game that leaves the set open continues only to the next number with the score it made.
	sample_document test(2);
	check(test.begin());
	test.won_game();
	check(is(test.read(3).find("winner"), "left") && is(test.read(4).find("type"), "between_games_ready"));
	const auto sealed = test.driver.sealed_game();
	check(sealed && sealed->outcome == winner::left && !sealed->terminal && sealed->games.left == 1 && sealed->end_boundary == 11);
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	check(test.driver.continue_game(next, 11, 0x8000008c));
	check(test.events.identity().game_number == 2 && test.events.last_command() == 1);
	check(is(test.read(5).find("type"), "command_applied"));
}

PBD_TEST(PbdLobbySetDriver, ADecidedGameIsNeverReplayed)
{
	// The draw's replay marker after a decided game is refused, so a decided game can never be played again.
	sample_document test(2);
	check(test.begin());
	test.won_game();
	command replay;
	replay.kind = command_kind::continue_game;
	replay.serial = 1;
	replay.game_number = 1;
	replay.replay = true;
	check(!test.driver.continue_game(replay, 11, 0x8000008c));
	check(!test.driver.healthy());
	check(is(test.read(5).find("code"), "natural_continuation_unverified"));
	check(test.events.identity().game_number == 1 && test.events.last_command() == 0);
}

PBD_TEST(PbdLobbySetDriver, TheWinnerCannotPickAgain)
{
	// Only the loser picks again: Left won, so a load naming the Left side is refused before anything is acknowledged.
	sample_document test(3, true);
	check(test.begin());
	test.won_game();
	const auto previous = *test.driver.rematch_state();
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	next.rematch = pbd::rematch::load{1, 2, previous.end_frame, 1, previous.selected, previous.rules, false};
	next.rematch->repick = 0;
	check(!test.driver.continue_game(next, 11, 0x8000008c) && !test.driver.healthy());
	check(is(test.read(5).find("code"), "rematch_load_changed") && test.events.last_command() == 0);
}

PBD_TEST(PbdLobbySetDriver, AReplayAfterADrawKeepsTheCharacters)
{
	// A drawn game has no loser: its replay cannot change a character.
	sample_document test;
	check(test.begin());
	test.drawn_game();
	const auto previous = *test.driver.rematch_state();
	command replay;
	replay.kind = command_kind::continue_game;
	replay.serial = 1;
	replay.game_number = 1;
	replay.replay = true;
	replay.rematch = pbd::rematch::load{1, 1, previous.end_frame, 1, previous.selected, previous.rules, false};
	replay.rematch->repick = 0;
	check(!test.driver.continue_game(replay, 17, 0x8000008c) && !test.driver.healthy());
	check(is(test.read(6).find("code"), "rematch_load_changed"));
}

PBD_TEST(PbdLobbySetDriver, OnlyAQuitAgainstAPeerThatStillPlaysGivesUpTheSeat)
{
	// The first end gives up the seat only for a deliberate quit while the other PC is still sending (the update latch's finish).
	using pbd::lobby_set::end_facts;
	using pbd::lobby_set::leave_on_end;
	end_facts quit;
	quit.user_stop = true;
	quit.still_collecting = true;
	quit.peer_watched = true;
	quit.peer_heard_us = 5000000;
	quit.now_us = 5400000;
	check(leave_on_end(quit));
	auto closed = quit;
	closed.user_stop = false;
	closed.window_close = true;
	check(leave_on_end(closed));
	// A crash, a kill or any other stop is not a quit.
	auto other = quit;
	other.user_stop = false;
	check(!leave_on_end(other));
	// A guard failure, a desync stop, a refused contract or the lobby's end_set came first.
	auto later = quit;
	later.still_collecting = false;
	check(!leave_on_end(later));
	auto closed_later = closed;
	closed_later.still_collecting = false;
	check(!leave_on_end(closed_later));
	// The other PC ended, fell silent for a second, or never sent a valid datagram.
	auto ended = quit;
	ended.peer_ended = true;
	check(!leave_on_end(ended));
	auto silent = quit;
	silent.now_us = quit.peer_heard_us + pbd::lobby_set::leave_peer_silence_us;
	check(!leave_on_end(silent));
	auto recent = silent;
	recent.now_us -= 1;
	check(leave_on_end(recent));
	auto closed_silent = closed;
	closed_silent.now_us = silent.now_us;
	check(!leave_on_end(closed_silent));
	auto never = quit;
	never.peer_heard_us = 0;
	check(!leave_on_end(never));
	// A datagram stamped after this end read the clock.
	auto ahead = quit;
	ahead.now_us = quit.peer_heard_us - 1;
	check(leave_on_end(ahead));
	// Without the fail-stop receiver nothing watches the other PC, and the quit stands as made.
	auto unwatched = never;
	unwatched.peer_watched = false;
	check(leave_on_end(unwatched));
}

PBD_TEST(PbdLobbySetDriver, EventsReportThePicksTheGameApplied)
{
	// In-game selection: the events report what the game applied (here stage 17, rows 12 and 32), never the manifest's
	// empty picks, under the contract 2 schema.
	sample_document test(2, true);
	check(test.begin());
	test.won_game();
	const auto started = test.read(1), result = test.read(3);
	check(is(started.find("schema"), "pbd-set-contract-2") && is(started.find("type"), "game_started"));
	check(started.find("stageId")->text == "17" && started.find("leftCharacterRow")->text == "12" && started.find("rightCharacterRow")->text == "32");
	check(is(result.find("type"), "game_result") && result.find("stageId")->text == "17");
	check(result.find("leftCharacterRow")->text == "12" && result.find("rightCharacterRow")->text == "32");
	// The next game is chosen in the select again: its start and result report that game's picks.
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	check(test.driver.continue_game(next, 11, 0x8000008c));
	const auto second = applied(0x0b, 0x4f, 0x4d);
	check(test.record(11, phase::vs, 0, 0, winner::none, second));
	check(test.record(12, phase::character_intro, 0, 0, winner::none, second));
	for (std::uint32_t won = 1, boundary = 13; won <= 3; ++won)
	{
		check(test.record(boundary++, phase::round_intro, 0, 0, winner::none, second));
		check(test.record(boundary++, phase::fight, 0, 0, winner::none, second));
		check(test.record(boundary++, phase::round_result, 0, won, winner::none, second));
	}
	check(test.record(22, phase::match_end, 0, 3, winner::right, second));
	check(test.publish(22));
	const auto restarted = test.read(6), decided = test.read(8);
	check(is(restarted.find("type"), "game_started") && restarted.find("gameNumber")->text == "2");
	check(restarted.find("stageId")->text == "11" && restarted.find("leftCharacterRow")->text == "79" && restarted.find("rightCharacterRow")->text == "77");
	check(is(decided.find("type"), "game_result") && is(decided.find("winner"), "right"));
	check(decided.find("stageId")->text == "11" && decided.find("leftCharacterRow")->text == "79");
}

PBD_TEST(PbdLobbySetDriver, AnUnevenHandicapRefusesTheGame)
{
	// Both life bars start full in every lobby game, fixed or chosen in the game: any other applied handicap refuses the game.
	for (const bool chosen : {false, true})
		for (const auto& handicap : {std::array<std::uint32_t, 2>{90, 100}, std::array<std::uint32_t, 2>{100, 0}, std::array<std::uint32_t, 2>{0, 0}})
		{
			sample_document test(1, chosen);
			check(test.begin());
			auto uneven = applied(17, 12, 32);
			uneven.handicap = handicap;
			check(test.record(0, phase::vs));
			check(test.record(1, phase::character_intro, 0, 0, winner::none, uneven));
			check(!test.publish(2));
			check(test.events.last_event() == 1);
			check(is(test.read(1).find("code"), "applied_handicap_uneven"));
		}
}

PBD_TEST(PbdLobbySetDriver, ReadPicksOutsideTheAgreedRulesAreRefused)
{
	for (const auto& unread : {applied(0x0b, 0x4f, 0x4d, 5),
			 applied(0x0b, max_character_row + 1, 0x4d), applied(max_stage_id + 1, 0x4f, 0x4d)})
	{
		// Another round rule or a pick outside the native tables refuses the game before it is reported.
		sample_document test(1, true);
		check(test.begin());
		check(test.record(0, phase::vs));
		check(test.record(1, phase::character_intro, 0, 0, winner::none, unread));
		check(!test.publish(2));
		check(test.events.last_event() == 1);
		check(is(test.read(1).find("code"), "applied_selection_unverified"));
	}
}

PBD_TEST(PbdLobbySetDriver, OnlyAConfirmedReadablePickDecidesAdmission)
{
	for (const bool wrong : {false, true})
	{
		sample_document test;
		check(test.begin(true, true) && test.record(0, phase::vs) && test.record(1, phase::character_intro));
		check(test.record(2, phase::round_intro, 0, 0, winner::none, {}));
		check(test.publish(3) && test.driver.active() && !test.events.last_event());
		auto picks = applied(wrong ? 18 : 17, 12, 32);
		picks.pending_phase = 4;
		picks.round_verified = true;
		check(test.record(3, phase::round_intro, 0, 0, winner::none, picks));
		check(test.publish(4) == !wrong);
		check(wrong ? is(test.read(1).find("code"), "applied_selection_mismatch") : is(test.read(1).find("type"), "game_started"));
	}
}

PBD_TEST(PbdLobbySetDriver, MissingPicksEndWithoutAResultOnlyAfterTheFight)
{
	for (const bool chosen : {false, true})
	{
		sample_document test(1, chosen);
		check(test.begin() && test.record(0, phase::vs));
		check(test.record(1, phase::character_intro, 0, 0, winner::none, {}));
		std::uint32_t at = 2;
		for (std::uint32_t won = 1; won <= 3; ++won)
		{
			check(test.record(at++, phase::round_intro, won - 1, 0, winner::none, {}));
			check(test.record(at++, phase::fight, won - 1, 0, winner::none, {}));
			check(test.record(at++, phase::round_result, won));
			check(test.publish(at) && test.driver.active() && !test.driver.confirmed_progress());
		}
		check(!test.events.last_event());
		check(test.record(at, phase::match_end, 3, 0, winner::left) && !test.publish(at));
		check(test.driver.complete() && !test.driver.can_continue() && !test.driver.sealed_game());
		check(!test.stream_ended.empty() && !test.publish(at + 1));
		test.driver.write_refusal();
		check(test.events.last_event() == 1);
		const auto ended = test.read(1);
		check(is(ended.find("type"), "contract_error") && is(ended.find("code"), "applied_selection_unverified"));
		check(!ended.find("winner") && !ended.find("score") && !ended.find("roundWins"));
	}
}

PBD_TEST(PbdLobbySetDriver, ThePresentationLimitCoversTheCountdowns)
{
	// The bound covers every countdown the manifest admits: 30 s and 15 s keep presentation_frames, the longest countdowns get
	// their own length plus the margin, and a fixed set keeps the pre-selection's bound.
	auto longest = identity(1, true);
	check(pbd::lobby_set::presentation_limit(longest) == pbd::lobby_set::presentation_frames);
	check(pbd::lobby_set::presentation_limit(identity()) == pbd::lobby_set::fixed_presentation_frames);
	longest.selection.character_seconds = max_selection_seconds;
	longest.selection.stage_seconds = max_selection_seconds;
	check(pbd::lobby_set::presentation_limit(longest) == 2u * max_selection_seconds * 60u + pbd::lobby_set::presentation_margin_frames);
}

PBD_TEST(PbdLobbySetDriver, InputBeforeTheGameStartsIsHeldForABoundedTime)
{
	// Before a game starts, confirmed input of the select and the load is held for at most presentation_frames frames; past that
	// the game has no stream.
	sample_document test(1, true);
	check(test.begin());
	const auto bound = static_cast<std::uint32_t>(pbd::lobby_set::presentation_frames);
	for (std::uint32_t i = 0; i < bound; ++i)
	{
		check(test.record(i, phase::loading));
		check(test.publish(i + 1));
	}
	check(test.driver.healthy() && test.events.last_event() == 0);
	check(test.record(bound, phase::loading));
	check(test.publish(bound + 1) && test.driver.healthy() && test.events.last_event() == 0);
	check(test.stream_ended == "the time before the fight ran past what the stream holds");
}

PBD_TEST(PbdLobbySetDriver, OnlyAnUpdateAGameCanStartAtNeedsItsSettings)
{
	const auto at = [](phase value)
	{
		observation o;
		o.native_phase = value;
		return o;
	};
	sample_document test;
	check(test.begin(true, true));
	check(test.driver.can_start_at(at(phase::round_intro)));
	check(!test.driver.can_start_at(at(phase::character_intro)) && !test.driver.can_start_at(at(phase::fight)));
	auto called = applied(17, 12, 32);
	called.pending_phase = 4;
	called.round_ordinal = 1;
	called.round_verified = true;
	check(test.record(0, phase::vs) && test.record(1, phase::character_intro));
	check(test.record(2, phase::round_intro, 0, 0, winner::none, called) && test.publish(3));
	check(!test.driver.can_start_at(at(phase::round_intro)), "a started game still asked for its settings");
}

// The select lists the boss stage as 0x23. The game turns it into 0x25 only when Jinpachi does not fight on it.
PBD_TEST(PbdLobbySetDriver, AGameOnTheBossStageWithTheBossKeepsItsResult)
{
	sample_document test(2, true);
	check(test.begin());
	const auto picks = applied(0x23, 81, 32);
	check(test.record(0, phase::vs, 0, 0, winner::none, picks));
	check(test.record(1, phase::character_intro, 0, 0, winner::none, picks));
	for (std::uint32_t won = 1, boundary = 2; won <= 3; ++won)
	{
		check(test.record(boundary++, phase::round_intro, 0, 0, winner::none, picks));
		check(test.record(boundary++, phase::fight, 0, 0, winner::none, picks));
		check(test.record(boundary++, phase::round_result, won, 0, winner::none, picks));
	}
	check(test.record(11, phase::match_end, 3, 0, winner::left, picks));
	check(test.publish(11) && test.driver.healthy(), "the played game was refused");
	const auto sealed = test.driver.sealed_game();
	check(sealed && sealed->games.left == 1);
	check(is(test.read(1).find("type"), "game_started") && test.read(1).find("stageId")->text == "37");
	check(is(test.read(3).find("type"), "game_result") && is(test.read(3).find("winner"), "left"));
	// The same fighters and stage again, as the launcher loads them from this result.
	const auto previous = *test.driver.rematch_state();
	const pbd::rematch::load again{1, 2, previous.end_frame, previous.epoch + 1, previous.selected, previous.rules};
	check(pbd::rematch::validate(again, previous, false) == pbd::rematch::error::none);
}

PBD_TEST(PbdLobbySetDriver, AFixedRematchCanWaitAtAllThreeGates)
{
	sample_document test(2);
	pbd::lobby_set::clean_start start{123, 7, std::string(64, 'b'), "NPUB30009", true};
	start.direct_start = start.exit_gate = true;
	start.stream = pbd::lobby_set::stream_start::from_selection;
	check(test.driver.begin(0, 0x8000007b, std::move(start)));
	auto first = applied(17, 12, 32);
	first.pending_phase = 4;
	first.round_verified = true;
	check(test.record(0, phase::vs) && test.record(1, phase::character_intro));
	for (std::uint32_t won = 1, at = 2; won <= 3; ++won)
	{
		check(test.record(at++, phase::round_intro, won - 1, 0, winner::none, first));
		check(test.record(at++, phase::fight));
		check(test.record(at++, phase::round_result, won));
	}
	check(test.record(11, phase::match_end, 3, 0, winner::left) && test.publish(11) && test.stream_ended.empty());
	const auto previous = test.driver.rematch_state();
	check(previous);
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	next.rematch = pbd::rematch::load{1, 2, previous->end_frame, 1, previous->selected, previous->rules};
	check(test.driver.continue_game(next, 11, 0x8000008c));
	std::uint32_t boundary = 11;
	for (const auto scene : {1u, 8u, 12u})
		for (unsigned i = 0; i < 4200; ++i)
		{
			check(test.record(boundary, phase::loading));
			check(test.driver.publish_through(++boundary, [](auto)
				{
					return true;
				},
				[](auto)
				{
					return pbd::lobby_set::input_records{{}, {}, true};
				},
				[scene](std::uint32_t at)
				{
					return pbd::lobby_set::sync_facts{at, 0, at, scene, 7, 1, {}, true};
				}));
		}
	check(test.driver.healthy() && test.stream_ended.empty());
	check(test.read(test.events.last_event()).find("firstFrame")->text == "12585");
}
