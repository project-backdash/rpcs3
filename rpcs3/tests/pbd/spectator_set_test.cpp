#include "spectator_channel_fixture.h"

#include "Emu/PBD/core/match/pbd_rematch_json.h"
#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <filesystem>
#include <string>
#include <string_view>

using namespace watch_fixture;
using exit_state = local_channel::exit_state;

// A game's start may name the values the players' games wrote for the stock Ranked screens; the watcher writes the same.
// Display only: a malformed value shows none rather than ending the watch.
PBD_TEST(PbdSpectatorChannel, BeginGameCarriesTheRankScreens)
{
	sample_document f;
	f.prepare();
	check(!f.input.rank_screens());
	f.begin(1, 0, nullptr, true, fixed_picks + R"("rankScreens":{"stakeLeft":1,"stakeRight":2,"promoteLeft":11,"promoteRight":-1},)");
	pbd::rank_stakes::game_values written;
	written.stake = {1, 2};
	written.promote = {11, -1};
	check(f.input.rank_screens() == written);
	sample_document odd;
	odd.prepare();
	odd.begin(1, 0, nullptr, true, fixed_picks + R"("rankScreens":{"stakeLeft":7,"stakeRight":0,"promoteLeft":-1,"promoteRight":-1},)");
	check(odd.input.healthy() && !odd.input.rank_screens());
}

PBD_TEST(PbdSpectatorChannel, EachGameNamesItsThrowBreakRule)
{
	// The rule a game runs with comes with that game, as the players' game_started names it: an automatic delay is applied
	// after the stream's first game_preparing, so the stream's policy cannot name it. Absent, the game runs without it.
	const auto rule = [](const std::string& record)
	{
		return fixed_picks + "\"throwBreakLookahead\":" + record + ",";
	};
	{
		sample_document f;
		f.prepare();
		f.begin();
		check(!f.input.throw_break_setting().any(), "a game from before the rule plays without it");
		sample_document g;
		g.prepare();
		g.begin(1, 0, nullptr, true, rule(R"({"version":2,"left":3,"right":2})"));
		check(g.input.throw_break_setting().lookahead == std::array<std::uint32_t, 2>{3, 2} &&
				  g.input.throw_break_setting() != pbd::throw_break::lookahead_setting{{3, 2}},
			"version 2 keeps its own rule at the same L");
		sample_document h;
		h.prepare();
		h.begin(1, 0, nullptr, true, rule(R"({"version":3,"left":2,"right":4,"techRolls":true})"));
		check(h.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{2, 4}, true}, "the developer's tech-roll switch");
	}
	for (const char* bad : {R"({"version":2,"left":0,"right":0})", R"({"version":2,"left":7,"right":3})", R"({"version":2,"left":3})",
			 R"({"version":2,"left":3,"right":3,"techRolls":false})", R"({"version":2,"left":3,"right":3,"other":1})", R"({"left":3,"right":3})",
			 R"({"version":4,"left":3,"right":3})", "3"})
	{
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, false, rule(bad));
		check(f.input.reason() == "game_control_unverified", std::string("refused: ") + bad);
	}
	{
		// A game of the retired rule, which read the held fighter's whole word ahead, refuses with its own reason.
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, false, rule(R"({"version":1,"left":3,"right":3})"));
		check(f.input.reason() == pbd::throw_break::retired_refusal, "a begin_game of the retired rule");
	}
	{
		// A selection stream begins its game before the delay is applied; the witness from its game_started names the rule.
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		check(!f.input.throw_break_setting().any());
		const native_round round{4, 1, {0x1234, 0xabcd}};
		const auto witness = "\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::json::serialize(round.json());
		f.control(witness + R"(,"throwBreakLookahead":{"version":3,"left":3,"right":3})");
		check(f.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{3, 3}}, "the witness fills it in");
		f.control(witness);
		check(f.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{3, 3}}, "a witness that names none keeps it");
		f.control(witness + R"(,"throwBreakLookahead":{"version":3,"left":2,"right":2})", false);
		check(f.input.reason() == "native_round_control_invalid", "and none changes it");
		sample_document g;
		g.prepare();
		g.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		g.control(witness + R"(,"throwBreakLookahead":{"version":1,"left":3,"right":3})", false);
		check(g.input.reason() == pbd::throw_break::retired_refusal, "a witness of the retired rule");
	}
	{
		// A capsule's game names the rule in its capsule and in its begin_game, which must agree.
		auto m = identity();
		m.start_capsule = "fixture";
		m.capsule_game = 3;
		m.watch_first_frame = 7;
		m.source_origin = 106;
		m.watch_game_origin = 100;
		m.capsule_throw_break = {{3, 3}};
		const auto capsule_start = [](const std::string& fields)
		{
			return "\"type\":\"begin_game\",\"gameNumber\":3,\"originBoundary\":100,\"originCounter\":2147483825,\"kind\":\"capsule_start\"," + fields +
			       "\"roundsPerGame\":3";
		};
		sample_document same(false, m);
		same.prepare();
		same.control(capsule_start(rule(R"({"version":3,"left":3,"right":3})")));
		check(same.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{3, 3}});
		sample_document older(false, m);
		older.prepare();
		older.control(capsule_start(rule(R"({"version":2,"left":3,"right":3})")), false);
		check(older.input.reason() == "spectator_capsule_identity_mismatch", "equal delays cannot hide a different version");
		sample_document other(false, m);
		other.prepare();
		other.control(capsule_start(fixed_picks), false);
		check(other.input.reason() == "spectator_capsule_identity_mismatch", "a begin_game that names another rule than its capsule");
	}
}

namespace
{
	// What the session asks a watch about where it stands.
	struct standing
	{
		bool prepared = true, active = false, visible = false, between = false, awaiting_end = false, drawn = false, healthy = true, stopped = false;
		u32 next = 1;
		bool operator==(const standing&) const = default;
	};
	standing standing_of(const local_channel& input)
	{
		return {input.prepared(), input.game_active(), input.visible(), input.between_games(), input.awaiting_end(), input.drawn(),
			input.healthy(), input.stopped(), input.next_game()};
	}
	const std::string shown_control = "\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"delayFrames\":120,"
									  "\"score\":{\"left\":0,\"right\":0},\"leftName\":\"Left\",\"rightName\":\"Right\"";
} // namespace

PBD_TEST(PbdSpectatorChannel, AWatchPassesThroughEveryGameOfItsSet)
{
	sample_document f;
	check(standing_of(f.input) == standing{.prepared = false, .between = true}, "nothing proved yet");
	f.prepare();
	check(standing_of(f.input) == standing{.between = true}, "no game yet");
	f.begin();
	f.control(shown_control);
	const standing opening{.active = true, .next = 2};
	check(standing_of(f.input) == opening, "the game loads under the cover");
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash) && standing_of(f.input) == opening);
	f.play(0, true);
	const standing playing{.active = true, .visible = true, .next = 2};
	check(standing_of(f.input) == playing, "its intro was read back");
	f.play(1);
	check(standing_of(f.input) == playing && !f.input.reserve(), "no input is held");
	f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
	check(standing_of(f.input) == standing{.active = true, .visible = true, .awaiting_end = true, .next = 2});
	check(f.finish(2) && standing_of(f.input) == standing{.between = true, .next = 2}, "a decided game");
	f.begin(2, 2);
	check(standing_of(f.input) == standing{.active = true, .next = 3}, "the next game starts under the cover again");
	f.packet(2, 2, 0, 2);
	check(f.input.poll_input(test_hash));
	f.play(2, true);
	f.play(3);
	f.control("\"type\":\"end_game\",\"gameNumber\":2,\"finalFrame\":2");
	check(f.finish(4, true) && standing_of(f.input) == standing{.between = true, .drawn = true, .next = 2}, "a drawn game's number comes again");
	f.begin(2, 4, nullptr, false);
	check(
		standing_of(f.input) == standing{.between = true, .drawn = true, .healthy = false, .stopped = true, .next = 2}, "its replay without a load is a stop");
	check(f.input.games_begun() == 2 && !f.input.reserve());
}

PBD_TEST(PbdSpectatorChannel, AGameMayBeNamedBeforeTheStartIsProved)
{
	sample_document f;
	f.begin();
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash) && !f.input.reserve());
	check(standing_of(f.input) == standing{.prepared = false, .active = true, .next = 2}, "its input waits for the start");
	f.prepare();
	check(f.input.poll_input(test_hash));
	f.play(0, true);
	check(!f.input.prepare(9, 0x01000000, 0, 0x8000004d, identity().checkpoint, identity().emulator) && f.input.reason() == "clean_start_unverified",
		"a start is proved once");
}

PBD_TEST(PbdSpectatorChannel, AWatchFromTheSelectShowsItUnlessTheGameLoadsStraightIn)
{
	for (const bool direct : {false, true})
	{
		auto m = identity();
		m.direct_start = direct;
		sample_document f(false, m);
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		f.control(shown_control);
		const native_round round{4, 1, {0x1234, 0xabcd}};
		f.control("\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::json::serialize(round.json()));
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash) && !f.input.visible());
		f.play(0);
		check(f.input.visible() != direct, "one frame of the select has run");
		check(f.input.reserve() && f.input.verify_state(1, 1, 17, 0x8000004e, 7, {11, 22, 33}) &&
			  f.input.expose(0x01000000, 1, 17, 12, 32, 3, true, &round) && f.input.commit(0x01000000, 0x12efc, 1, f.completed(), {0x40, 0x20}));
		check(f.input.visible());
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(2) && !f.input.visible(), "the frames that ran do not show the finished game");
	}
}

PBD_TEST(PbdSpectatorChannel, AWatchKeepsHowItEnded)
{
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.control("\"type\":\"stop\"");
		check(standing_of(f.input) == standing{.active = true, .healthy = false, .stopped = true, .next = 2} && f.input.reason().empty());
		check(!f.input.close("window_closed") && f.input.reason().empty(), "a stopped watch is not closed again");
		check(!f.input.refuse("late") && f.input.stopped() && f.input.reason().empty(), "and a refusal leaves it a stop");
		check(!std::filesystem::exists(f.directory / "spectator-native-2.json"), "no refusal follows a stop");
	}
	{
		sample_document f;
		f.prepare();
		f.begin();
		check(!f.input.refuse("first") && standing_of(f.input) == standing{.active = true, .healthy = false, .next = 2} && f.input.reason() == "first");
		const auto refused = json_parser(f.report(2)).parse();
		check(refused.value && is(refused.value->find("type"), "refused") && is(refused.value->find("reason"), "first"));
		check(!f.input.refuse("second") && f.input.reason() == "first" && !std::filesystem::exists(f.directory / "spectator-native-3.json"),
			"the watch keeps the reason it gave the launcher");
		check(!f.input.close("window_closed") && !f.input.stopped() && f.input.reason() == "first");
		check(!f.input.poll_control() && !f.input.poll_input(test_hash) && !f.input.reserve());
	}
	check(!local_channel("not-an-absolute-path", identity()).healthy());
}

PBD_TEST(PbdSpectatorChannel, IntroKeepsItsFrameWhileTheRoundControlCatchesUp)
{
	for (const bool denied : {false, true})
	{
		const native_round round{4, 1, {0x1234, 0xabcd}};
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		f.packet(1, 1, 0, 0, 1 + pbd::throw_break::max_lookahead);
		check(f.input.poll_input(test_hash) && f.input.reserve());
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		f.queue_control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"delayFrames\":120,"
						"\"score\":{\"left\":0,\"right\":0},\"leftName\":\"Left\",\"rightName\":\"Right\"");
		const auto witness = "\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::json::serialize(round.json());
		const auto file = f.directory / "spectator-control-3.json";
		if (denied)
			check(std::filesystem::create_directory(file));
		else
			f.queue_control(witness);
		std::chrono::steady_clock::time_point now{};
		const auto service = [&](bool idle)
		{
			check(f.input.display().delay_frames == 120 && !f.input.consumed());
			if (idle)
			{
				check(denied && std::filesystem::remove(file));
				now += std::chrono::milliseconds(999);
				f.queue_control(witness);
			}
			return true;
		};
		check(f.input.await_round(service, [&]
			{
				return now;
			}));
		check(f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &round));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
	}
}

PBD_TEST(PbdSpectatorChannel, NativeRoundState)
{
	{
		const native_round round{4, 1, {0x1234, 0xabcd}};
		const auto fields = fixed_picks + "\"roundWitnessRequired\":true,";
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, true, fields);
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"delayFrames\":120,\"score\":{\"left\":0,\"right\":0},"
				  "\"leftName\":\"Left\",\"rightName\":\"Right\"");
		check(f.input.needs_round_state() && !f.input.visible());
		f.packet(1, 1, 0, 0, 1 + pbd::throw_break::max_lookahead);
		check(f.input.poll_input(test_hash));
		check(!f.input.visible());
		f.play(0);
		check(f.input.visible() && !load_presentation(9).hidden);
		const auto round_state = "\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::json::serialize(round.json());
		f.control(round_state);
		f.control(round_state);
		check(f.input.reserve());
		check(f.input.verify_state(1, 1, 17, 0x8000004e, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 1, 17, 12, 32, 3, true, &round));
		check(f.input.commit(0x01000000, 0x12efc, 1, f.completed(), {0x40, 0x20}));
		for (u32 boundary = 2; boundary <= pbd::throw_break::max_lookahead; ++boundary)
			f.play(boundary);
		const u32 final_frame = 1 + pbd::throw_break::max_lookahead;
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":" + std::to_string(final_frame));
		check(f.finish(final_frame));
		f.begin(2, final_frame, nullptr, true, fields);
		check(f.input.needs_round_state() && !f.input.visible());
	}
	{
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		f.packet(1, 1, 0, 0, 1 + pbd::throw_break::max_lookahead);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		const native_round round{4, 1, {0x1234, 0xabcd}};
		check(!f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &round));
		check(f.input.reason() == "native_round_start_missing" && load_presentation(9).hidden);
	}
	{
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		const native_round round{4, 1, {0x1234, 0xabcd}}, wrong{4, 1, {0x1234, 0xabce}};
		f.control("\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::json::serialize(round.json()));
		f.control("\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::json::serialize(wrong.json()), false);
		check(f.input.reason() == "native_round_start_mismatch");
	}
	{
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, false, fixed_picks + "\"roundWitnessRequired\":false,");
		check(f.input.reason() == "native_round_control_invalid");
	}
}

PBD_TEST(PbdSpectatorChannel, RoundStateMismatchRefusals)
{
	// A viewer needs the same round data across games and must reproduce the announced start before showing the fight.
	{
		const native_round round{4, 1, {0x1234, 0xabcd}};
		sample_document f;
		f.prepare();
		f.begin(1, 0, &round);
		check(f.input.needs_round_state());
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &round));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(2));
		f.begin(2, 2, nullptr, false);
		check(f.input.reason() == "native_round_contract_changed");
	}
	{
		const native_round round{4, 1, {0x1234, 0xabcd}}, wrong{4, 1, {0x1234, 0xabce}};
		sample_document f;
		f.prepare();
		f.begin(1, 0, &round);
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(!f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &wrong));
		check(f.input.reason() == "native_round_start_mismatch" && load_presentation(9).hidden && f.input.consumed() == 0);
	}
	{
		const native_round wrong{5, 1, {0x1234, 0xabcd}};
		sample_document f;
		f.prepare();
		f.begin(1, 0, &wrong, false);
		check(f.input.reason() == "native_round_control_invalid");
	}
}

PBD_TEST(PbdSpectatorChannel, InGamePickBinding)
{
	{
		// Pick fields in the manifest and the controls: all numbers within the native bounds, or all null or left out.
		const auto all = parse_picks("{\"stageId\":5,\"leftCharacterRow\":40,\"rightCharacterRow\":84}");
		check(all && *all && **all == (picks{5, 40, 84}));
		const auto none = parse_picks("{\"stageId\":null,\"leftCharacterRow\":null,\"rightCharacterRow\":null}");
		check(none && !*none);
		const auto left_out = parse_picks("{\"roundsPerGame\":3}");
		check(left_out && !*left_out);
		check(!parse_picks("{\"stageId\":5,\"leftCharacterRow\":null,\"rightCharacterRow\":84}"));
		check(!parse_picks("{\"stageId\":38,\"leftCharacterRow\":1,\"rightCharacterRow\":2}"));
		check(!parse_picks("{\"stageId\":1,\"leftCharacterRow\":85,\"rightCharacterRow\":2}"));
	}
	{
		// An in-game set: each game binds the picks its own intro shows, reports them as ready, and the next game may change them.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		const auto ready = json_parser(f.report(3)).parse();
		u32 pick = 0;
		check(ready.value && is(ready.value->find("type"), "ready") && number32(ready.value->find("stageId"), 5, 5, pick) &&
			  number32(ready.value->find("leftCharacterRow"), 40, 40, pick) && number32(ready.value->find("rightCharacterRow"), 41, 41, pick));
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(2));
		f.begin(2, 2, nullptr, true, "\"stageId\":null,\"leftCharacterRow\":null,\"rightCharacterRow\":null,");
		f.packet(2, 2, 0, 2);
		check(f.input.poll_input(test_hash));
		f.play(2, true, {0x25, 84, 0});
		f.play(3);
		check(f.input.healthy() && f.input.consumed() == 2);
		// The lobby's agreed picks after the intro only confirm what the game applied.
		check(f.game_picks(2, 0x25, 84, 0) && f.input.healthy());
	}
	{
		// The lobby's picks may come before the intro (in begin_game or a game_picks marker); the readback must then match them.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		check(f.game_picks(1, 5, 40, 41));
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		check(f.input.healthy());
	}
}

PBD_TEST(PbdSpectatorChannel, PickReportMismatchRefusals)
{
	// The viewer's introduction has the two fighters on opposite sides from the announced picks.
	{
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "\"stageId\":5,\"leftCharacterRow\":40,\"rightCharacterRow\":41,");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.refused_intro(0, {5, 41, 40}, "game_picks_mismatch");
	}
	{
		// After the intro a disagreeing report refuses, and so does a report for another game or with only some picks.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.game_picks(1, 6, 40, 41, false);
		check(f.input.reason() == "game_picks_mismatch");
	}
	{
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.game_picks(2, 5, 40, 41, false);
		check(f.input.reason() == "game_picks_invalid");
	}
	{
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, false, "\"stageId\":5,\"leftCharacterRow\":null,\"rightCharacterRow\":41,");
		check(f.input.reason() == "game_control_unverified");
	}
	{
		// An intro outside the native bounds is not a game's picks.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.refused_intro(0, {0x26, 1, 2}, "applied_intro_unverified");
	}
	{
		// A fixed set keeps its one binding: a game without its picks, a marker or an intro with other picks are refused.
		sample_document f;
		f.prepare();
		f.begin(1, 0, nullptr, false, "");
		check(f.input.reason() == "game_control_unverified");
	}
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.game_picks(1, 5, 12, 32, false);
		check(f.input.reason() == "game_picks_mismatch");
	}
}

PBD_TEST(PbdSpectatorChannel, DrawEndAndReplayMarkers)
{
	{
		sample_document f;
		f.prepare();
		f.begin();
		check(f.game_picks(1, 17, 12, 32));
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.refused_intro(0, {17, 12, 33}, "applied_intro_unverified");
	}
	{
		// A drawn game ends with "outcome":"draw" and the draw's notice on the cover. The lobby replays it under its own number;
		// a replay that starts without a load ends the watch as a stop with its reason, not a fault.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.awaiting_end() && f.finish(2, true));
		const auto ended = json_parser(f.report(5)).parse();
		check(ended.value && is(ended.value->find("type"), "ended") && is(ended.value->find("outcome"), "draw"));
		check(f.input.drawn() && f.input.healthy() && load_presentation(9).hidden && load_presentation(9).notice == draw_notice);
		f.begin(1, 2, nullptr, false, "");
		check(f.input.stopped() && !f.input.healthy() && f.input.reason() == "draw_replay" && load_presentation(9).notice == draw_notice);
		const auto stopped = json_parser(f.report(6)).parse();
		check(stopped.value && is(stopped.value->find("type"), "stopped") && is(stopped.value->find("reason"), "draw_replay"));
	}
	{
		// A decided game names no outcome, and a draw still needs the native end proof.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(!f.input.finish_game(2, exit_state::in_battle, local_channel::final_score{{3, 3}, std::nullopt}));
		check(f.input.reason() == "natural_end_unverified" && !f.input.drawn());
	}
	{
		// The drawn game's replay goes through the select again: its picks marker carries the same game number with other
		// fighters. It ends the watch as the replay's begin_game does, and is never checked against the drawn game.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(2, true));
		f.game_picks(1, 6, 50, 51, false);
		check(f.input.stopped() && f.input.reason() == "draw_replay");
		const auto stopped = json_parser(f.report(6)).parse();
		check(stopped.value && is(stopped.value->find("type"), "stopped") && is(stopped.value->find("reason"), "draw_replay"));
	}
}

PBD_TEST(PbdSpectatorChannel, DrawReplayEndWatermark)
{
	{
		// So does the replay's end watermark, which no longer belongs to a game this watch is playing.
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(2, true));
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":7", false);
		check(f.input.stopped() && f.input.reason() == "draw_replay");
	}
}

PBD_TEST(PbdSpectatorChannel, RematchOptionReadback)
{
	for (unsigned changed = 0; changed < 6; ++changed)
	{
		sample_document f(true);
		f.prepare();
		unsigned reads = 0;
		pbd::rematch::options actual;
		const auto read = [&](pbd::rematch::options& out)
		{
			++reads;
			out = actual;
			return changed != 5;
		};
		f.queue_control("\"type\":\"begin_game\",\"gameNumber\":1,\"originBoundary\":0,\"originCounter\":2147483725,"
				  "\"kind\":\"clean_character_select\",\"roundsPerGame\":3,\"roundWitnessRequired\":true");
		check(f.input.poll_control(read) && f.input.poll_control(read) && !reads);
		const native_round round{4, 0, {1, 2}};
		f.control("\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" +
				  pbd::json::serialize(round.json()));
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve() && f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &round));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		pbd::rematch::load load{1, 2, 2, 1, {{12, 32}, 23}, actual, true};
		switch (changed)
		{
		case 1: load.end_frame++; break;
		case 2: load.selected.rows[1]++; break;
		case 3: load.epoch++; break;
		case 4: actual.time_index++; break;
		}
		const auto text = pbd::json::serialize(pbd::rematch::load_json(load));
		f.queue_control("\"type\":\"begin_game\",\"gameNumber\":2,\"originBoundary\":2,\"originCounter\":2147483727,"
				  "\"kind\":\"natural_vs\",\"roundsPerGame\":3,\"roundWitnessRequired\":true,\"load\":" +
					  text);
		check(f.input.poll_control(read) && !reads);
		check(f.finish(2));
		check(f.input.poll_control(read) == (changed == 0) && reads == 1);
		if (changed)
		{
			check(f.input.reason() == (changed == 5 ? "rematch_options_unverified" : "rematch_load_changed"));
			continue;
		}
		const auto queued = f.input.take_rematch();
		check(queued && queued->first == load);
		check(queued->second.end_frame == 2 && queued->second.selected.stage == 17 && !f.input.take_rematch());
		// Its round witness has not come: the game holds the largest L before its first frame runs.
		f.packet(2, 2, 0, 2, 1 + pbd::throw_break::max_lookahead);
		check(f.input.poll_input(test_hash));
		f.play(2);
		check(!f.input.visible());
	}
}

PBD_TEST(PbdSpectatorChannel, RematchLoadAndGameNumber)
{
	{
		sample_document f(true);
		f.prepare();
		const native_round round{4, 0, {1, 2}};
		pbd::rematch::options actual;
		const auto begin = [&](u32 game, u32 origin, const pbd::rematch::load* load)
		{
			f.control("\"type\":\"begin_game\",\"gameNumber\":" + std::to_string(game) +
						  ",\"originBoundary\":" + std::to_string(origin) + ",\"originCounter\":2147483725,\"kind\":\"" +
						  (game == 1 ? "clean_character_select" : "natural_vs") +
						  "\",\"roundsPerGame\":3,\"roundWitnessRequired\":true" +
						  (load ? ",\"load\":" + pbd::json::serialize(pbd::rematch::load_json(*load)) : ""),
				true, &actual);
		};
		begin(1, 0, nullptr);
		for (u32 game = 1; game <= 2; ++game)
		{
			const u32 origin = (game - 1) * 2;
			f.control("\"type\":\"game_witness\",\"gameNumber\":" + std::to_string(game) +
					  ",\"nativeRound\":" + pbd::json::serialize(round.json()));
			f.packet(game, game, 0, origin);
			check(f.input.poll_input(test_hash));
			check(f.input.reserve() && f.input.verify_state(origin, 1, 17, 0x8000004d + origin, 7, {11, 22, 33}));
			check(f.input.expose(0x01000000, origin, 17, 12, 32, 3, true, &round));
			check(f.input.commit(0x01000000, 0x12efc, origin, f.completed(), {0x40, 0x20}));
			f.play(origin + 1);
			f.control("\"type\":\"end_game\",\"gameNumber\":" + std::to_string(game) + ",\"finalFrame\":2");
			check(f.finish(origin + 2));
			const pbd::rematch::load load{game, game + 1, 2, game, {{12, 32}, game == 1 ? 17u : 23u}, actual, game == 2};
			begin(game + 1, origin + 2, &load);
			const auto queued = f.input.take_rematch();
			check(queued && queued->first == load && queued->second.game == game && queued->second.end_frame == 2);
			check(queued->second.selected.stage == 17 && !f.input.take_rematch());
		}
		check(f.input.game() == 3 && f.input.healthy());
	}
}

PBD_TEST(PbdSpectatorChannel, DrawnGameAndItsReplay)
{
	// A drawn game is played again under its number, from the load that belongs to the draw.
	const native_round round{4, 0, {1, 2}};
	const std::string round_field = ",\"nativeRound\":" + pbd::json::serialize(round.json());
	pbd::rematch::options actual;
	const auto begin = [&](sample_document& f, u32 game, u32 origin, const pbd::rematch::load* load, bool valid = true)
	{
		f.control("\"type\":\"begin_game\",\"gameNumber\":" + std::to_string(game) +
					  ",\"originBoundary\":" + std::to_string(origin) + ",\"originCounter\":2147483725,\"kind\":\"" +
					  (load ? "natural_vs" : "clean_character_select") + "\"," + fixed_picks + "\"roundsPerGame\":3" + round_field +
					  (load ? ",\"load\":" + pbd::json::serialize(pbd::rematch::load_json(*load)) : ""),
			valid, &actual);
	};
	const auto play = [&](sample_document& f, u32 boundary, u32 recorded, bool intro)
	{
		check(f.input.reserve() && f.input.verify_state(boundary, 1, 17, 0x8000004d + recorded, 7, {11, 22, 33}));
		if (intro)
			check(f.input.expose(0x01000000, boundary, 17, 12, 32, 3, true, &round));
		check(f.input.commit(0x01000000, 0x12efc, boundary, f.completed(), {0x40, 0x20}));
	};
	const auto first_game = [&](sample_document& f, std::optional<bool> drawn)
	{
		f.prepare();
		begin(f, 1, 0, nullptr);
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		play(f, 0, 0, true);
		play(f, 1, 1, false);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(drawn ? f.finish(2, *drawn) : f.input.finish_game(2, exit_state::left_battle, std::nullopt));
	};
	// Without a score the next load says which it is: the same number replays a draw, the next one goes on with the set.
	{
		sample_document f;
		first_game(f, std::nullopt);
		// A repeated game number alone cannot stand in for the draw's validated load.
		f.control(R"("type":"begin_game","gameNumber":1,"originBoundary":2,"originCounter":2147483725,"kind":"natural_vs",)" +
					  fixed_picks + "\"roundsPerGame\":3" + round_field,
			false, &actual);
		check(f.input.reason() == "rematch_load_missing" && f.input.games_begun() == 1);
	}
	for (const u32 next_game : {1u, 2u})
	{
		sample_document f;
		first_game(f, std::nullopt);
		const pbd::rematch::load load{1, next_game, 2, 1, {{12, 32}, 17}, actual, false};
		begin(f, next_game, 2, &load);
		check(f.input.healthy() && f.input.game() == next_game);
	}
	{
		sample_document f;
		first_game(f, true);
		check(f.input.drawn() && f.input.next_game() == 1);
		f.control("\"type\":\"waiting\",\"gameNumber\":2,\"phase\":\"between_games\"");
		check(!f.input.alive_at());
		f.control("\"type\":\"waiting\",\"gameNumber\":1,\"phase\":\"between_games\"");
		check(f.input.alive_at() && load_presentation(9).notice == draw_notice);
		const pbd::rematch::load replay{1, 1, 2, 1, {{12, 32}, 17}, actual, false};
		begin(f, 1, 2, &replay);
		const auto queued = f.input.take_rematch();
		check(queued && queued->first == replay && queued->second.game == 1);
		check(f.input.game() == 1 && f.input.games_begun() == 2 && !f.input.drawn() && load_presentation(9).notice.empty());
		f.packet(2, 1, 0, 2);
		check(f.input.poll_input(test_hash));
		play(f, 2, 2, true);
		play(f, 3, 3, false);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(4) && f.input.next_game() == 2);
		const pbd::rematch::load next{1, 2, 2, 2, {{12, 32}, 17}, actual, false};
		begin(f, 2, 4, &next);
		check(f.input.healthy() && f.input.game() == 2 && f.input.games_begun() == 3);
	}
	{
		// The game after a draw is its replay on the same stage, and only a draw repeats a number.
		struct refused_load
		{
			bool drawn;
			u32 next_game;
			bool random_stage;
			std::string_view reason;
		};
		for (const auto& [drawn, next_game, random_stage, reason] : {
				 refused_load{true, 2, false, "game_control_unverified"},
				 refused_load{true, 1, true, "rematch_load_changed"},
				 refused_load{false, 1, false, "game_control_unverified"}})
		{
			sample_document f;
			first_game(f, drawn);
			const pbd::rematch::load load{1, next_game, 2, 1, {{12, 32}, random_stage ? 23u : 17u}, actual, random_stage};
			begin(f, next_game, 2, &load, false);
			check(f.input.reason() == reason);
		}
	}
	{
		// The replay of the game a watch joined partway is played from its own first frame: what bound the start capsule to
		// the frame it stood at does not bind the replay's frame of the same number.
		auto m = identity();
		m.start_capsule = "fixture";
		m.capsule_game = 3;
		m.watch_first_frame = 2;
		m.source_origin = 106;
		m.watch_game_origin = 100;
		m.source_segment = m.input_segment = 1;
		sample_document f(false, m);
		f.prepare();
		check(f.input.set_native_anchor(5));
		f.control("\"type\":\"begin_game\",\"gameNumber\":3,\"originBoundary\":100,\"originCounter\":2147483825,"
				  "\"kind\":\"capsule_start\"," +
				  fixed_picks + "\"roundsPerGame\":3,\"capsuleRematchEpoch\":2" + round_field);
		f.packet(1, 3, 2, 107);
		check(f.input.poll_input(test_hash));
		play(f, 5, 107, true);
		play(f, 6, 108, false);
		f.control("\"type\":\"end_game\",\"gameNumber\":3,\"finalFrame\":4");
		check(f.finish(7, true));
		const pbd::rematch::load replay{3, 3, 4, 3, {{12, 32}, 17}, actual, false};
		begin(f, 3, 109, &replay);
		for (u32 packet = 0; packet < 2; ++packet)
		{
			const u32 first = 2 * packet;
			f.packet(2 + packet, 3, first, 109 + first);
			check(f.input.poll_input(test_hash));
			play(f, 7 + first, 109 + first, !packet);
			play(f, 8 + first, 110 + first, false);
		}
		check(f.input.healthy() && f.input.consumed() == 4);
	}
}

PBD_TEST(PbdSpectatorChannel, ACapsuleStartTakesTheRematchesOfEarlierSets)
{
	// The epoch does not start again with a next set, so it passes the rematches that one set can hold.
	for (const auto* epoch : {"18", "19", "400"})
	{
		auto m = identity();
		m.start_capsule = "fixture";
		m.capsule_game = 3;
		m.watch_first_frame = 2;
		m.source_origin = 106;
		m.watch_game_origin = 100;
		m.source_segment = m.input_segment = 1;
		sample_document f(false, m);
		f.prepare();
		check(f.input.set_native_anchor(5));
		f.control("\"type\":\"begin_game\",\"gameNumber\":3,\"originBoundary\":100,\"originCounter\":2147483825,"
				  "\"kind\":\"capsule_start\"," +
				  fixed_picks + "\"roundsPerGame\":3,\"capsuleRematchEpoch\":" + epoch);
	}
}

PBD_TEST(PbdSpectatorChannel, RoundStateRequiredPerGame)
{
	// Watching from the intro (no selection stream): the round call comes with each begin_game, and a Rematch load is queued
	// the same way. A watch that checks no round call refuses the load.
	for (const bool sampled : {true, false})
	{
		sample_document f(true);
		f.prepare();
		const native_round round{4, 0, {1, 2}};
		const std::string round_field = sampled ? ",\"nativeRound\":" + pbd::json::serialize(round.json()) : "";
		f.control("\"type\":\"begin_game\",\"gameNumber\":1,\"originBoundary\":0,\"originCounter\":2147483725,"
				  "\"kind\":\"clean_character_select\",\"roundsPerGame\":3" +
				  round_field);
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve() && f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, sampled ? &round : nullptr));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(2));
		pbd::rematch::options actual;
		const pbd::rematch::load load{1, 2, 2, 1, {{12, 32}, 17}, actual, false};
		f.control("\"type\":\"begin_game\",\"gameNumber\":2,\"originBoundary\":2,\"originCounter\":2147483727,"
				  "\"kind\":\"natural_vs\",\"roundsPerGame\":3" +
					  round_field + ",\"load\":" +
					  pbd::json::serialize(pbd::rematch::load_json(load)),
			sampled, &actual);
		if (!sampled)
		{
			check(f.input.reason() == "rematch_tail_unverified");
			continue;
		}
		const auto queued = f.input.take_rematch();
		check(queued && queued->first == load);
		check(queued->second.game == 1 && queued->second.end_frame == 2 && queued->second.selected.stage == 17);
		check(f.input.needs_round_state() && !f.input.take_rematch());
	}
}

PBD_TEST(PbdSpectatorChannel, RepickReadbackMatchesSource)
{
	// Change character: the Right side picks again. Its select plays from the recorded input and shows like any in-game select,
	// and the intro may name any row for the chooser but must keep the other row and the stage.
	for (unsigned variant = 0; variant < 5; ++variant)
	{
		sample_document f(true);
		f.prepare();
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"leftName\":\"Left\",\"rightName\":\"Right\","
				  "\"score\":{\"left\":0,\"right\":0},\"delayFrames\":180");
		f.control("\"type\":\"begin_game\",\"gameNumber\":1,\"originBoundary\":0,\"originCounter\":2147483725,"
				  "\"kind\":\"clean_character_select\",\"roundsPerGame\":3,\"roundWitnessRequired\":true");
		const native_round round{4, 0, {1, 2}};
		const auto round_state = [&](u32 game)
		{
			f.control("\"type\":\"game_witness\",\"gameNumber\":" + std::to_string(game) + ",\"nativeRound\":" + pbd::json::serialize(round.json()));
		};
		round_state(1);
		const bool boss = variant == 0 || variant == 4;
		const u32 stage = boss ? 37u : 17u, kept = boss ? 81u : 12u;
		if (variant == 0)
			check(f.game_picks(1, stage, kept, 32));
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve() && f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 0, boss ? 35u : stage, kept, 32, 3, true, &round));
		if (variant == 4)
			check(f.game_picks(1, stage, kept, 32));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.finish(2));
		pbd::rematch::options actual;
		pbd::rematch::load load{1, 2, 2, 1, {{kept, 32}, stage}, actual, false};
		load.repick = 1;
		f.control("\"type\":\"begin_game\",\"gameNumber\":2,\"originBoundary\":2,\"originCounter\":2147483727,"
				  "\"kind\":\"natural_vs\",\"roundsPerGame\":3,\"roundWitnessRequired\":true,\"load\":" +
					  pbd::json::serialize(pbd::rematch::load_json(load)),
			true, &actual);
		const auto queued = f.input.take_rematch();
		check(queued && queued->first == load && queued->first.repick == 1u);
		round_state(2);
		f.packet(2, 2, 0, 2);
		check(f.input.poll_input(test_hash));
		f.play(2);
		check(f.input.visible());
		// The lobby's report of the game is held to the same rule as the intro.
		if (variant == 3)
		{
			f.game_picks(2, 17, 13, 61, false);
			check(f.input.reason() == "game_picks_mismatch");
			continue;
		}
		if (variant == 0)
			check(f.game_picks(2, stage, kept, 61));
		const picks shown = variant == 1 ? picks{17, 13, 61} : variant == 2 ? picks{23, 12, 61} :
		                                                                      picks{boss ? 35u : stage, kept, 61};
		check(f.input.reserve() && f.input.verify_state(3, 1, 17, 0x8000004d + 3, 7, {11, 22, 33}));
		const bool exposed = f.input.expose(0x01000000, 3, shown.stage, shown.left, shown.right, 3, true, &round);
		check(exposed == boss);
		if (!boss)
			check(f.input.reason() == "rematch_picks_changed");
	}
}

// A score that cannot be read after all the input was played ends the game and not the watch. The report names no outcome,
// and the next game's load is taken whether it goes on with the set or replays a draw.
PBD_TEST(PbdSpectatorChannel, AnUnreadableScoreEndsTheGameAndTheWatchGoesOn)
{
	sample_document f(true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	f.play(1);
	f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
	check(f.input.awaiting_end() && f.input.finish_game(2, exit_state::left_battle, std::nullopt));
	check(f.input.healthy() && f.input.between_games() && !f.input.drawn());
	const auto ended = json_parser(f.report(5)).parse();
	check(ended.value && is(ended.value->find("type"), "ended") && !ended.value->find("outcome"));
}

// A score can still be incomplete when the source ends. The watch can follow the next game once all words
// have been applied, unless a known battle scene still needs more input.
PBD_TEST(PbdSpectatorChannel, OnlyAConfirmedRunningFightContradictsTheSourceEnd)
{
	for (const auto state : {exit_state::left_battle, exit_state::in_battle, exit_state::unread})
	{
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		f.control(R"("type":"end_game","gameNumber":1,"finalFrame":2)");
		using score_type = pbd::spectator::local_channel::final_score;
		const auto score = state == exit_state::unread ? score_type{{3, 3}, std::nullopt} : score_type{{1, 0}, 0u};
		if (state == exit_state::in_battle)
		{
			check(!f.input.finish_game(2, state, score) && f.input.reason() == "natural_end_unverified");
			continue;
		}
		check(f.input.finish_game(2, state, score) && f.input.healthy() && f.input.between_games());
		check(f.input.may_follow(1) && f.input.may_follow(2) && !f.input.drawn());
		const auto ended = json_parser(f.report(5)).parse();
		check(ended.value && !ended.value->find("outcome"));
		check(is(ended.value->find("localObservation"), state == exit_state::left_battle ? "exit_without_score" : "source_end_only"));
	}
}
