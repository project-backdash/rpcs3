#pragma once

#include "pbd_test.h"

#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pbd::test
{
	// The emulator that recorded the fixture, by its SHA-256. The reader takes a file from any emulator build.
	inline const std::string recorded_build = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
	inline const std::string closed_game =
		"{\"format\":\"pbd-replay-v2\",\"version\":2,\"draftRevision\":2,\"build\":{"
		"\"emulatorSha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\","
		"\"gameExecutableSha256\":\"b56e25e9210ed3c4fc19f3dfae686b7246aef386cdd4f88c80e0b89141ff887d\","
		"\"capsuleSchema\":\"pbd-game-start-capsule-draft-2\"},\"games\":[{\"number\":1,"
		"\"capsule\":{\"qualified\":false,\"selection\":{\"roundsToWin\":1,\"stage\":17}},"
		"\"match\":{\"number\":1,\"endReason\":\"completed\",\"resultQualified\":false,\"roundsToWin\":1,"
		"\"stage\":17,\"score\":{\"left\":1,\"right\":0},\"winner\":\"left\"},\"roundCapsules\":[],"
		"\"timeline\":{\"qualified\":false,\"ticks\":1,\"endTick\":1},"
		"\"inputStream\":[{\"ticks\":1,\"counter\":0,\"sourceSegment\":0,\"startTick\":0,\"changes\":[[0,0,0]]}]}]}";

	inline std::string replace(std::string text, std::string_view before, std::string_view after)
	{
		const auto offset = text.find(before);
		check(offset != std::string::npos);
		text.replace(offset, before.size(), after);
		return text;
	}

	// The file with one tick's sync facts, 48 bytes in the file's 64 letters: scene 8 (byte 12) and every other byte 0.
	inline std::string with_sync_facts(const std::string& file)
	{
		const std::string identity = "\"encoding\":\"pbd-sync-facts-v1\",\"definition\":\"pbd-peer-sync-v3\"";
		const std::string sync = "\"syncFacts\":{" + identity + ",\"data\":\"" + std::string(16, 'A') + "CAAA" +
		                         std::string(44, 'A') + "\"},";
		return replace(file, "\"roundCapsules\":", sync + "\"roundCapsules\":");
	}

	inline json::json_value open_game_capsule()
	{
		using json = pbd::json::json_value;
		const auto rng = json::object({{"sharedLibc140Hex", json::string(std::string(280, '0'))},
			{"flowLcg", json::array({json::number(4), json::number(5)})},
			{"mt", json::object({{"index", json::number(624)},
					   {"words", json::array(std::vector<json>(624, json::number(0)))}})},
			{"network", json::object({{"matchSeedLcg", json::number(1)}, {"state", json::number(2)}, {"count", json::number(3)}})},
			{"mokujin", json::object({{"stylesHex", json::string(std::string(36, '0'))},
							{"eligibilityHex", json::string(std::string(16, '0'))}})}});
		auto carry = pbd::replay_carry::encode_game_values({});
		carry.fields.insert(
			carry.fields.end(), {{"appliedHandicapPercent", json::array({json::number(100), json::number(125)})}, {"nativeReplayFlag", json::number(0)},
									{"nativeOrdinal", json::number(0)},
									{"styleProducer", json::object({{"nativeReplayFlag", json::number(0)}, {"nativeOrdinal", json::number(0)},
														  {"leftRow", json::number(0)}, {"rightRow", json::number(1)}, {"generatorContext", rng}})},
									{"roundOptionBytesHex", json::string(std::string(26, '0'))}, {"roundsOptionHex", json::string("03")},
									{"gameRuleWordsHex", json::string("000000000000000200000003" + std::string(64, '0'))}});
		return json::object({{"schema", json::string("pbd-game-start-capsule-draft-2")},
			{"anchor", json::string("before-native-match-initializer")}, {"initializer", json::number(2)},
			{"sessionSeed", json::number(123)},
			{"selection", json::object({{"leftRow", json::number(0)}, {"rightRow", json::number(1)},
							  {"stage", json::number(17)}, {"roundsToWin", json::number(3)}, {"roundTimeIndex", json::number(2)}})},
			{"hostContext", json::object({{"matchReseedsBefore", json::number(2)}, {"mobBatchesBefore", json::number(7)},
								{"segmentCounter", json::number(90)}})},
			{"carryOver", std::move(carry)}, {"generatorContext", rng}});
	}
} // namespace pbd::test
