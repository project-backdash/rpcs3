#include "replay_game_file_fixture.h"

#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/replay/pbd_replay_difference.h"
#include "Emu/PBD/core/util/pbd_base64.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
	namespace replay = pbd::replay_game_file;
	using pbd::test::check;
	using pbd::test::closed_game;
	using pbd::test::open_game_capsule;
	using pbd::test::recorded_build;
	using pbd::test::replace;
	using pbd::test::with_sync_facts;

	// A game start's carry naming each carried field but `except`. The decoder checks their values, not the reader.
	std::string carry_over(std::string_view except = {})
	{
		std::string fields;
		for (const auto name : pbd::replay_carry::carried_fields)
			if (name != except)
				fields += (fields.empty() ? "\"" : ",\"") + std::string(name) + "\":{}";
		return "\"carryOver\":{" + fields + "},";
	}
} // namespace

PBD_TEST(PbdReplayGameFile, AFileOfAnotherFormatOrDraftIsRefused)
{
	// A viewer opened a different kind of file or a revision this reader cannot interpret.
	check(replay::parse(closed_game).value);
	for (const auto wrong : {"pbd-replay-v1", "pbd-replay-v3"})
		check(!replay::parse(replace(closed_game, "pbd-replay-v2", wrong)).value, wrong);
	check(!replay::parse(replace(closed_game, "\"version\":2", "\"version\":1")).value);
	check(!replay::parse(replace(closed_game, "\"draftRevision\":2", "\"draftRevision\":3")).value);
}

PBD_TEST(PbdReplayGameFile, AFileFromAnyEmulatorBuildReadsAndNamesThatBuild)
{
	const auto recorded = replay::parse(closed_game);
	check(recorded.value && recorded.value->emulator == recorded_build, "the recording emulator is not named");
	const std::string other_build(64, 'e');
	const auto other = replay::parse(replace(closed_game, recorded_build, other_build));
	check(other.value, "a file recorded on another emulator build is refused");
	check(other.value->emulator == other_build, "another build's file names the wrong emulator");
}

PBD_TEST(PbdReplayGameFile, ADrawnGameReadsAndHasNoWinner)
{
	const auto both_won = replace(closed_game, "\"left\":1,\"right\":0", "\"left\":1,\"right\":1");
	const auto drawn = replay::parse(replace(both_won, "\"winner\":\"left\"", "\"winner\":null"));
	check(drawn.value && drawn.value->final_score == std::array<std::uint32_t, 2>{1, 1}, "a drawn game is refused");
	check(replay::parse(both_won).error == "native_final_score_required", "a draw with a winner is read");
	check(replay::parse(replace(closed_game, "\"winner\":\"left\"", "\"winner\":null")).error == "native_final_score_required",
		"a won game without its winner is read");
	const auto unfinished = replace(replace(closed_game, "\"left\":1", "\"left\":0"), "\"winner\":\"left\"", "\"winner\":null");
	check(replay::parse(unfinished).error == "native_final_score_required", "an unfinished game is read as a draw");
}

PBD_TEST(PbdReplayGameFile, RecordedTerminalResultMustMatchBothScores)
{
	// A saved result must agree with the rounds won by both players, including a double knockout.
	const auto three_rounds = replace(replace(closed_game, "\"roundsToWin\":1", "\"roundsToWin\":3"),
		"\"roundsToWin\":1", "\"roundsToWin\":3");
	const auto recorded = replay::parse(replace(three_rounds, "\"left\":1,\"right\":0", "\"left\":3,\"right\":1"));
	check(recorded.value && recorded.value->final_score == std::array<std::uint32_t, 2>{3, 1});
	const auto& expected = recorded.value->final_score;
	using pbd::replay_difference::final_score_outcome;
	const auto refused = [](const auto& outcome, std::string_view reason)
	{
		return outcome.refusal && std::string_view(outcome.refusal) == reason && !outcome.differs;
	};
	for (const bool exact : {false, true})
	{
		const auto match = final_score_outcome(expected, {3, 1}, true, exact);
		check(!match.refusal && !match.differs, "the observed score matches the parsed recording");
		const auto unreadable = final_score_outcome(expected, {3, 1}, false, exact);
		check(unreadable.unread && !unreadable.differs, "an unreadable score is not a known difference");
		if (exact)
			check(refused(unreadable, "native_replay_final_score_unavailable"), "exact playback refuses an unreadable score");
		else
			check(!unreadable.refusal, "normal playback ends on an unreadable score");

		for (const auto& observed : {std::array<std::uint32_t, 2>{1, 3}, std::array<std::uint32_t, 2>{3, 2}})
		{
			const auto outcome = final_score_outcome(expected, observed, true, exact);
			if (exact)
				check(refused(outcome, "native_replay_final_score_mismatch"), "exact playback refuses either score change");
			else
				check(!outcome.refusal && outcome.differs, "normal playback reports either score change and continues");
		}
	}
}

PBD_TEST(PbdReplayGameFile, ARecordingMayNameItsLauncherVersion)
{
	const auto file = replace(closed_game, "\"capsuleSchema\":", "\"launcherVersion\":\"0.40.20\",\"capsuleSchema\":");
	const auto recorded = replay::parse(with_sync_facts(file));
	check(recorded.value && recorded.value->emulator == recorded_build, "the launcher version prevents playback");
	check(replay::playback_refusal(recorded).empty(), "the recording build refuses its launcher label");
}

PBD_TEST(PbdReplayGameFile, TheThrowBreakRuleComesFromEachRound)
{
	using json = replay::json;
	const auto recorded = pbd::throw_break::lookahead_setting{{3, 3}};
	const auto rule_file = replay::parse(replace(closed_game, "pbd-game-start-capsule-draft-2", "pbd-game-start-capsule-draft-3"));
	check(rule_file.value, "a file whose games may name the rule");
	check(!replay::parse(replace(closed_game, "pbd-game-start-capsule-draft-2", "pbd-game-start-capsule-draft-5")).value, "a file of another schema");
	// Round capsules: each names the L from its first input on; one without it plays its round without the rule.
	const auto point = [](std::uint32_t initializer, std::uint32_t offset)
	{
		return json::object({{"initializer", json::number(initializer)}, {"nativeOrdinal", json::number(0)}, {"frameCounter", json::number(9)},
			{"inputOffset", json::number(offset)}, {"spawnSelector", json::number(0)}, {"sourceSegment", json::number(0)},
			{"generatorContext", json::object({})},
			{"scoreResult", json::array({json::array({json::number(0), json::number(0)}), json::array({json::number(0), json::number(0)})})}});
	};
	auto round = json::object({{"schema", json::string("pbd-round-start-capsule-draft-1")}, {"anchor", json::string("before-native-round-initializer")},
		{"round", json::number(1)}, {"cleanup", json{}}, {"ready", point(4, 0)}, {"qualified", json::boolean(false)}});
	{
		// Two rounds cannot start at the same input, also when each of them is right by itself.
		auto longer = replace(closed_game, "\"ticks\":1,\"endTick\":1", "\"ticks\":3,\"endTick\":3");
		longer = replace(longer, "{\"ticks\":1,", "{\"ticks\":3,");
		const auto file_of = [&](std::uint32_t second)
		{
			auto later = point(5, second), cleanup = point(6, 0), first = round;
			later.fields[1].second = cleanup.fields[1].second = json::number(1);
			first.fields[4].second = point(4, 1);
			auto next = round;
			next.fields[2].second = json::number(2);
			next.fields[3].second = cleanup;
			next.fields[4].second = later;
			return replace(longer, "\"roundCapsules\":[]", "\"roundCapsules\":[" + pbd::json::serialize(first) + "," + pbd::json::serialize(next) + "]");
		};
		check(replay::parse(file_of(2)).value, "a round after the first");
		check(replay::parse(file_of(1)).error == "replay_round_order", "a round at the start of the first");
	}
	const auto file_with = [&](const json& capsule)
	{
		return replace(closed_game, "\"roundCapsules\":[]", "\"roundCapsules\":[" + pbd::json::serialize(capsule) + "]");
	};
	const auto plain = replay::parse(file_with(round));
	check(plain.value && plain.value->rounds.size() == 1 && !plain.value->rounds[0].throw_break, "an incomplete round that names no rule");
	round.fields.emplace_back(std::string(pbd::throw_break::record_key), pbd::throw_break::record_json(recorded));
	const auto with_rule = replay::parse(file_with(round));
	check(with_rule.value && with_rule.value->rounds[0].throw_break == recorded, "the round's L");
	round.fields.back().second = json::object({{"version", json::number(2)}, {"left", json::number(0)}, {"right", json::number(0)}});
	check(replay::parse(file_with(round)).error == "replay_round_throw_break", "a round naming no L refuses the file");
	round.fields.back().second = json::object({{"version", json::number(2)}, {"left", json::number(3)}, {"right", json::number(3)}});
	const auto old = replay::parse(file_with(round));
	check(old.value && old.value->rounds[0].throw_break && old.value->rounds[0].throw_break->lookahead == recorded.lookahead &&
			  old.value->rounds[0].throw_break != recorded,
		"the same L under version 2 keeps the original rule");
	round.fields.back().second = json::object({{"version", json::number(4)}, {"left", json::number(3)}, {"right", json::number(3)}});
	check(replay::parse(file_with(round)).error == "replay_round_throw_break", "and so does a round of another rule");
	round.fields.back().second = json::object({{"version", json::number(1)}, {"left", json::number(3)}, {"right", json::number(3)}});
	check(replay::parse(file_with(round)).error == pbd::throw_break::retired_refusal, "a round of the retired rule, with its own reason");
}

PBD_TEST(PbdReplayGameFile, RankedRoundNumbersFollowRecordedInputsAfterAJump)
{
	const std::array<std::uint32_t, 5> starts{140, 2947, 5561, 8143, 10905};
	for (std::size_t i = 0; i < starts.size(); ++i)
	{
		check(replay::recorded_round(0b11111, starts, starts[i]).round == i + 1,
			"a jumped round uses the recorded native ordinal, including during its intro");
		check(replay::recorded_round(0b11111, starts, starts[i] + 1).round == i + 1,
			"the boundary after a jump keeps the same round without another fight transition");
	}
}

PBD_TEST(PbdReplayGameFile, EveryBuildPlaysAFileOnlyWithItsSyncFacts)
{
	for (const auto& build : {recorded_build, std::string(64, 'e')})
	{
		const auto text = replace(closed_game, recorded_build, build);
		const auto bare = replay::parse(text);
		check(replay::playback_refusal(bare) == "replay_sync_facts_required", "a file with no sync checks is played");
		const auto checked = replay::parse(with_sync_facts(text));
		check(checked.value && checked.value->sync.size() == 1, "the sync facts do not read");
		check(replay::playback_refusal(checked).empty(), "a file with sync checks is refused");
	}
	check(replay::playback_refusal(replay::parse("")) == "replay_file_size", "a file that does not parse plays");
}

PBD_TEST(PbdReplayGameFile, ALaterGameRequiresItsCarryAndSyncFacts)
{
	// Starting a rematch directly skips the game that produced its carried state.
	// parse ties the game's number to its match's.
	const auto second = replace(replace(closed_game, "\"games\":[{\"number\":1,", "\"games\":[{\"number\":2,"),
		"\"match\":{\"number\":1,", "\"match\":{\"number\":2,");
	const auto carried = replace(second, "\"capsule\":{", "\"capsule\":{" + carry_over());
	const auto first = replay::parse(closed_game), bare = replay::parse(second), whole = replay::parse(carried);
	check(first.value && bare.value && whole.value && bare.value->number == 2, "the fixtures do not read");
	for (const auto name : pbd::replay_carry::carried_fields)
	{
		const auto part = replay::parse(with_sync_facts(replace(second, "\"capsule\":{", "\"capsule\":{" + carry_over(name))));
		check(part.value && replay::playback_refusal(part) == "replay_previous_game_carry_required",
			"a later game without one carried field is played");
	}
	check(replay::playback_refusal(bare) == "replay_sync_facts_required",
		"a later game without its carry plays with nothing to check against");
	check(replay::playback_refusal(whole) == "replay_sync_facts_required", "a carried later game bypasses sync checks");
	check(replay::playback_refusal(replay::parse(with_sync_facts(carried))).empty(), "a complete older game is refused");
	check(replay::playback_refusal(replay::parse(with_sync_facts(second))) == "replay_previous_game_carry_required",
		"a later game without its carry is played with the wrong start");
}

PBD_TEST(PbdReplayGameFile, AGameFromARecorderBeforeTheCarriedFieldsReadsWithoutInventingThem)
{
	// The carry such a recorder wrote at a game start: the match history and the rules, no carried field.
	const std::string older = "\"carryOver\":{\"nativeOrdinal\":0,\"vsMatchHistory\":{\"schema\":"
							  "\"dr-vs-match-history-draft-1\",\"completedGames\":1,\"wins\":[0,1]},"
							  "\"appliedHandicapPercent\":[100,100],\"nativeReplayFlag\":0,"
							  "\"roundsOptionHex\":\"03\"},";
	const auto start = [&](const std::string& file)
	{
		return replay::parse(replace(file, "\"capsule\":{", "\"capsule\":{" + older));
	};
	const auto first = start(closed_game);
	const auto second = start(replace(replace(closed_game, "\"games\":[{\"number\":1,", "\"games\":[{\"number\":2,"),
		"\"match\":{\"number\":1,", "\"match\":{\"number\":2,"));
	check(first.value && second.value, "a game start without the carried fields is refused");
	const auto values = pbd::replay_carry::decode_game_values(*second.value->capsule.find("carryOver"));
	check(values.value && values.value->history && values.value->history->wins == std::array<std::uint16_t, 2>{0, 1},
		"the match history does not decode");
	check(!values.value->flow && !values.value->records && !values.value->planar && !values.value->bone_segments,
		"a carried field absent from the file is invented");
}

PBD_TEST(PbdReplayGameFile, AStopIsInTheLastRecordedRoundStartedAtOrBeforeIt)
{
	const std::array<std::uint32_t, 3> starts{100, 700, 1300};
	const auto at = [&](std::uint32_t recorded, std::size_t offset)
	{
		return replay::recorded_round(recorded, starts, offset);
	};
	check(at(0b111, 40).round == 0 && at(0b111, 40).start == 0, "an input before round 1 is in a round");
	check(at(0b111, 699).round == 1, "the input before round 2 is not in round 1");
	check(at(0b111, 700).round == 2 && at(0b111, 700).start == 700, "round 2's first input is not in round 2");
	check(at(0b101, 900).round == 1 && at(0b101, 900).start == 100, "an input of a round never recorded is not in the one before");
	check(at(0b101, 1300).round == 3 && at(0b101, 1300).start == 1300, "a round after one never recorded is lost");
	check(at(0, 1300).round == 0, "an input is in a round with none recorded");
}

PBD_TEST(PbdReplayGameFile, AllTruncatedPrefixesOversizedInputAndDuplicateKeysAreRefused)
{
	// A partial copy or ambiguous edit must fail before a viewer starts playback.
	for (std::size_t size = 0; size < closed_game.size(); size++)
		check(!replay::parse(std::string_view(closed_game).substr(0, size)).value);
	check(!replay::parse(std::string(replay::max_file_bytes + 1, ' ')).value);
	check(!replay::parse(closed_game + "{}").value);
	check(!replay::parse(replace(closed_game, "\"version\":2", "\"version\":1,\"version\":2")).value);
}

PBD_TEST(PbdReplayGameFile, DenseLauncherRecordingKeepsEveryInputAndSyncFact)
{
	// Each frame changes input and carries a complete, independently generated sync row.
	constexpr std::uint32_t ticks = 9000, segment = 512, first_boundary = 101;
	const auto count = std::to_string(ticks);
	std::string changes;
	changes.reserve(ticks * 14);
	std::vector<std::uint8_t> facts;
	facts.reserve(ticks * 48);
	const auto append_word = [&facts](std::uint64_t word, unsigned size)
	{
		for (unsigned byte = 0; byte < size; ++byte)
			facts.push_back(static_cast<std::uint8_t>(word >> (byte * 8)));
	};
	for (std::uint32_t i = 0; i < ticks; ++i)
	{
		if (i)
			changes += ',';
		changes += '[' + std::to_string(i) + (i % 2 ? ",32,0]" : ",64,0]");
		for (const auto word : {first_boundary + i, segment, i, 17u, 7u, 0u})
			append_word(word, 4);
		for (const std::uint64_t word : {11u, 22u, 33u})
			append_word(word, 8);
	}
	const auto timeline = "\"ticks\":1,\"endTick\":1";
	const auto dense_timeline = "\"ticks\":" + count + ",\"endTick\":" + count;
	const auto single = "{\"ticks\":1,\"counter\":0,\"sourceSegment\":0,\"startTick\":0,\"changes\":[[0,0,0]]}";
	const auto dense = "{\"ticks\":" + count + ",\"counter\":0,\"sourceSegment\":" + std::to_string(segment) +
	                   ",\"startTick\":0,\"changes\":[" + changes + "]}";
	const auto sync = "\"syncFacts\":{\"encoding\":\"pbd-sync-facts-v1\",\"definition\":\"pbd-peer-sync-v3\",\"data\":\"" +
	                  pbd::base64::encode(facts, pbd::base64::alphabet::url) + "\"},";
	const auto text = replace(replace(replace(closed_game, timeline, dense_timeline), single, dense),
		"\"roundCapsules\":", sync + "\"roundCapsules\":");
	const auto file = replay::parse(text);
	check(file.value, file.error);
	check(replay::playback_refusal(file).empty());
	check(file.value->inputs.size() == 9000 && file.value->sync.size() == 9000);
	for (std::uint32_t i = 0; i < 9000; ++i)
	{
		const auto& input = file.value->inputs[i];
		check(input.segment == segment && input.counter == i &&
			  input.words == std::array<std::uint16_t, 2>{i % 2 ? std::uint16_t{32} : std::uint16_t{64}, 0});
		check(file.value->sync[i].boundary == 101 + i && file.value->sync[i].segment == segment);
	}
}

PBD_TEST(PbdReplayGameFile, EachChangeHoldsBothWordsUntilTheNextOne)
{
	const auto timeline = replace(closed_game, R"("ticks":1,"endTick":1)", R"("ticks":6,"endTick":6)");
	const auto text = replace(timeline, R"("ticks":1,"counter":0,"sourceSegment":0,"startTick":0,"changes":[[0,0,0]])",
		R"("ticks":6,"counter":92,"sourceSegment":3,"startTick":0,"changes":[[0,32,0],[2,0,64],[5,16,8]])");
	const auto file = replay::parse(text);
	check(file.value && file.value->inputs.size() == 6);
	using pair = std::array<std::uint16_t, 2>;
	constexpr pair expected[]{{32, 0}, {32, 0}, {0, 64}, {0, 64}, {0, 64}, {16, 8}};
	for (std::uint32_t i = 0; i < std::size(expected); ++i)
	{
		const auto& input = file.value->inputs[i];
		check(input.segment == 3 && input.counter == 92 + i);
		check(input.words == expected[i]);
	}
	for (const auto* bad : {"[1,32,0],[2,0,64]", "[0,32,0],[0,0,64]", "[0,32,0],[5,0,64]"})
		check(replay::parse(replace(text, "[0,32,0],[2,0,64]", bad)).error == "replay_input_change_order");
}

PBD_TEST(PbdReplayGameFile, EveryAdmittedFrameMayStartItsOwnInputSegment)
{
	const auto ticks = std::to_string(replay::max_inputs);
	auto text = replace(closed_game, "\"ticks\":1,\"endTick\":1", "\"ticks\":" + ticks + ",\"endTick\":" + ticks);
	const auto stream = text.find("\"inputStream\":");
	check(stream != std::string::npos);
	text.resize(stream);
	text += "\"inputStream\":[";
	for (std::size_t i = 0; i < replay::max_inputs; ++i)
	{
		if (i)
			text += ',';
		text += "{\"ticks\":1,\"counter\":0,\"sourceSegment\":0,\"startTick\":" + std::to_string(i) +
		        ",\"changes\":[[0,64,32]]}";
	}
	text += "]}]}";
	const auto file = replay::parse(text);
	check(file.value, file.error);
	check(file.value->inputs.size() == replay::max_inputs);
	for (const auto& input : file.value->inputs)
		check(input.counter == 0 && input.words == std::array<std::uint16_t, 2>{64, 32});
}

PBD_TEST(PbdReplayGameFile, MissingIdentityAndUnsafeInputExtentsAreRefused)
{
	// A damaged file cannot identify the game or supply a bounded input timeline.
	for (const auto& [before, after] : {
			 std::pair{"\"build\":", "\"missingBuild\":"},
			 std::pair{"\"emulatorSha256\":", "\"emulator\":"},
			 std::pair{"\"emulatorSha256\":\"0", "\"emulatorSha256\":\""},
			 std::pair{"\"emulatorSha256\":\"0", "\"emulatorSha256\":\"G"},
			 std::pair{"\"emulatorSha256\":\"0123456789abcdef", "\"emulatorSha256\":\"0123456789ABCDEF"},
			 std::pair{"\"number\":1", "\"number\":0"},
			 std::pair{"\"ticks\":1", "\"ticks\":100001"},
			 std::pair{"\"startTick\":0", "\"startTick\":1"},
			 std::pair{"[0,0,0]", "[0,65536,0]"},
			 std::pair{"[0,0,0]", "[0,-1,0]"},
			 std::pair{"\"qualified\":false", "\"qualified\":true"}})
		check(!replay::parse(replace(closed_game, before, after)).value);
}

PBD_TEST(PbdReplayGameFile, TheRecordedPlayersNamesAreReadForDisplayOnly)
{
	const auto bare = replay::parse(closed_game);
	check(bare.value && bare.value->names[0].empty() && bare.value->names[1].empty(), "a file without players names somebody");
	const auto named = replay::parse(replace(closed_game, "\"stage\":17,\"score\"",
		"\"players\":{\"left\":{\"id\":\"p1\",\"name\":\"Ant\",\"row\":0},\"right\":{\"id\":\"p2\",\"name\":\"Koi\",\"row\":1}},"
		"\"stage\":17,\"score\""));
	check(named.value && named.value->names[0] == "Ant" && named.value->names[1] == "Koi", "the recorded names are not read");
	// Anything else where a name belongs names nobody and still plays: the names never decide whether a file loads.
	const auto odd = replay::parse(replace(closed_game, "\"stage\":17,\"score\"",
		"\"players\":{\"left\":{\"name\":7},\"right\":\"Koi\"},\"stage\":17,\"score\""));
	check(odd.value && odd.value->names[0].empty() && odd.value->names[1].empty(), "an odd players field is not ignored");
	// The bars draw a name every frame: a long one is cut between two characters, and one with a line break names nobody.
	const auto wild = replay::parse(replace(closed_game, "\"stage\":17,\"score\"",
		"\"players\":{\"left\":{\"name\":\"fifteen letters\\u00e9 and on\"},\"right\":{\"name\":\"Ko\\ni\"}},\"stage\":17,\"score\""));
	check(wild.value && wild.value->names[0] == "fifteen letters" && wild.value->names[1].empty(), "a name the bars cannot draw is passed on");
}

PBD_TEST(PbdReplayGameFile, TheFightersRecordsReadWholeFromAGameStart)
{
	// The records are one string of 9,024 digits, longer than a set channel string may be.
	std::string digits;
	while (digits.size() < 2 * pbd::replay_memory::actor_records_bytes)
		digits += "0123456789abcdef";
	const auto file = replay::parse(replace(closed_game, "\"capsule\":{",
		"\"capsule\":{\"carryOver\":{\"actorRecords\":{\"bytesHex\":\"" + digits + "\",\"schema\":\"pbd-actor-records-1\"}},"));
	check(file.value, "a game start with the records is refused");
	const auto* carry = file.value->capsule.find("carryOver");
	check(carry, "the carried values are dropped");
	const auto values = pbd::replay_carry::decode_game_values(*carry);
	check(values.value && values.value->records, "the records do not decode");
	const auto& bytes = values.value->records->bytes;
	check(bytes.front() == 0x01 && bytes[1] == 0x23 && bytes.back() == 0xef, "the records decode to other bytes");
}

PBD_TEST(PbdReplayGameFile, CompleteRoundPointsKeepFlowAndFighterRecords)
{
	using namespace pbd::replay_carry;
	using json = replay::json;
	actor_records records;
	records.bytes.fill(0x7a);
	const game_values values{vs_match_history{2, {1, 0}}, previous_game_flow{{11, 1, 0, 44, 45}},
		actor_planar_terms{}, std::uint8_t{0}, actor_transform_sum{}, actor_descriptor_code{}, actor_descriptor_deltas{},
		actor_reaction_cursor{}, actor_motion_step{}, actor_last_reaction_code{}, actor_reaction_conditions{},
		actor_bone_segments{}, actor_reaction_result{}, actor_hit_contacts{}, actor_segment_deltas{},
		actor_scalar_bits{}, actor_scalar_bits{}, actor_scalar_bits{}, records};
	const auto point = json::object({{"initializer", json::number(4)}, {"nativeOrdinal", json::number(0)},
		{"frameCounter", json::number(90)}, {"inputOffset", json::number(0)}, {"sourceSegment", json::number(0)},
		{"spawnSelector", json::number(0)},
		{"scoreResult", json::array({json::array({json::number(0), json::number(0)}),
							json::array({json::number(0), json::number(0)})})},
		{"generatorContext", *open_game_capsule().find("generatorContext")}, {"carryOver", encode_game_values(values)}});
	const auto cap = json::object({{"schema", json::string("pbd-round-start-capsule-draft-2")},
		{"anchor", json::string("before-native-round-initializer")}, {"round", json::number(1)},
		{"qualified", json::boolean(false)}, {"cleanup", json{}}, {"ready", point}});
	const auto text = pbd::json::serialize(cap);
	const auto file = replace(closed_game, "\"roundCapsules\":[]", "\"roundCapsules\":[" + text + "]");
	const auto read = replay::parse(file);
	check(read.value && read.value->rounds.size() == 1 && read.value->rounds[0].ready.carry,
		"a complete round point lost its retained values");
	const auto& saved = *read.value->rounds[0].ready.carry;
	check(saved.flow && saved.flow->words == values.flow->words && saved.records && *saved.records == records,
		"a complete round point changed its flow words or fighter bytes");
	const auto partial = replay::parse(replace(file, "\"actorRecords\":", "\"missingRecords\":"));
	check(partial.value && !partial.value->rounds[0].ready.carry, "a round without its fighter records costs the replay or keeps half a start");
	check(replay::parse(replace(file, "\"spawnSelector\":0,", "")).value, "a value that playback does not use is required");
	const auto legacy = replay::parse(replace(file, "pbd-round-start-capsule-draft-2", "pbd-round-start-capsule-draft-1"));
	check(legacy.value && !legacy.value->rounds[0].ready.carry,
		"an older coordinate-only point invents complete reconstruction data");
}

PBD_TEST(PbdReplayGameFile, SyncFactsRefuseWrongExtentAlphabetAndNativePolicy)
{
	// The viewer needs a complete sync record for each input before playback can compare the two.
	for (const auto& text : {std::string(63, 'A'), std::string(65, 'A'), std::string(64, '!'), std::string(64, 'A')})
	{
		bool refused = false;
		try
		{
			(void)replay::sync_point(text);
		}
		catch (const std::invalid_argument&)
		{
			refused = true;
		}
		check(refused);
	}
}
