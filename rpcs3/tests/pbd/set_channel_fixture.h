#pragma once

// The set channel tests' sets: one with fixed characters and one that picks in the game's select, with the envelopes and
// commands a launcher writes for them.
#include "pbd_test.h"

#include "Emu/PBD/core/match/pbd_set_channel.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace set_fixture
{
	using pbd::test::check;
	using namespace pbd::set_channel;
	inline const running_build supported{"43zr", "fingerprint"};
	inline const std::string sample_document =
		R"({"schema":"pbd-set-contract-1","sessionId":"session-1","setId":"set-1","matchId":"match-1","gameNumber":1,"localMemberId":"left-member","localSide":"left","left":{"memberId":"left-member","name":"Left","character":{"id":"nina_williams","row":12}},"right":{"memberId":"right-member","name":"Right","character":{"id":"bryan_fury","row":32}},"stage":{"rule":"fixed","id":17},"rules":{"firstToGames":2,"roundsPerGame":3},"score":{"left":0,"right":0},"build":"43zr","compat":"fingerprint","spectator":{"publishConfirmedInputs":true,"encoding":"pbd-pad-v1"}})";

	inline std::string changed(std::string text, std::string_view from, std::string_view to)
	{
		const auto at = text.find(from);
		check(at != std::string::npos);
		text.replace(at, from.size(), to);
		return text;
	}
	inline std::string envelope(std::string_view fields, std::uint64_t serial = 1)
	{
		return "{\"schema\":\"pbd-set-contract-1\",\"sessionId\":\"session-1\",\"setId\":\"set-1\",\"serial\":" + std::to_string(serial) + ',' +
		       std::string(fields) + '}';
	}
	inline json_value picks(std::uint32_t game = 1, std::uint32_t stage = 17, std::uint32_t left = 12, std::uint32_t right = 32)
	{
		return json_value::object({{"gameNumber", json_value::number(game)}, {"stageId", json_value::number(stage)},
			{"leftCharacterRow", json_value::number(left)}, {"rightCharacterRow", json_value::number(right)}});
	}
	// Contract 2 with the stock selection: no characters, the Right side picks the stage, and both countdowns.
	inline const std::string in_game_manifest_text =
		R"({"schema":"pbd-set-contract-2","sessionId":"session-1","setId":"set-1","matchId":"match-1","gameNumber":1,"localMemberId":"right-member","localSide":"right","left":{"memberId":"left-member","name":"Left","character":null},"right":{"memberId":"right-member","name":"Right","character":null},"stage":{"rule":"in_game","picker":"right"},"rules":{"firstToGames":2,"roundsPerGame":3},"score":{"left":0,"right":0},"build":"43zr","compat":"fingerprint","spectator":{"publishConfirmedInputs":true,"encoding":"pbd-pad-v1"},"selection":{"mode":"in_game","characterSeconds":30,"stageSeconds":15}})";
	inline std::string envelope_in_game(std::string_view fields, std::uint64_t serial = 1)
	{
		return "{\"schema\":\"pbd-set-contract-2\",\"sessionId\":\"session-1\",\"setId\":\"set-1\",\"serial\":" + std::to_string(serial) + ',' +
		       std::string(fields) + '}';
	}

	inline manifest session_from(const std::string& text)
	{
		const auto admitted = parse_manifest(text, supported);
		check(admitted.value);
		return *admitted.value;
	}
	inline manifest fixed_session()
	{
		return session_from(sample_document);
	}
	inline manifest selected_session()
	{
		return session_from(in_game_manifest_text);
	}
	inline const std::string next_fixed_game = envelope(R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0})");
	inline const std::string next_selected_game = envelope_in_game(R"("type":"continue_game","gameNumber":2,"score":{"left":0,"right":1})");

	// Join Battle's command: the next set, set-2, first to 3.
	inline const std::string next_set_fields = R"("type":"next_set","nextSetId":"set-2","matchId":"match-2","gameNumber":1,)"
										R"("score":{"left":0,"right":0},"rules":{"firstToGames":3,"roundsPerGame":3})";
} // namespace set_fixture
