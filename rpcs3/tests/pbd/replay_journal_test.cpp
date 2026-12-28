#include "pbd_test_directory.h"

#include "Emu/PBD/core/replay/pbd_replay_journal.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

using pbd::test::check;

PBD_TEST(PbdReplayJournal, KeepsRoundBarriersAndConsecutiveGamesOnTheWriter)
{
	const pbd::test::temporary_directory scratch;
	const auto& directory = scratch.path;
	{
		pbd::replay::journal output;
		output.start();
		const auto first = directory / "game-1.partial.jsonl", second = directory / "game-2.partial.jsonl";
		check(output.open(first));
		check(output.append("game_start\n", true));
		check(output.append("input-1\n", false));
		check(output.append("round_start\n", true));
		check(output.append("input-2\n", false));
		check(output.append("game_end\n", true));
		check(output.close() && output.open(second));
		check(output.append("next_game_start\n", true) && output.close());
		check(output.drain() && output.healthy());
		check(pbd::json::read_text(first).value == "game_start\ninput-1\nround_start\ninput-2\ngame_end\n");
		check(pbd::json::read_text(second).value == "next_game_start\n");
	}
	{
		pbd::replay::journal collision;
		collision.start();
		check(collision.open(directory / "game-1.partial.jsonl"));
		check(!collision.drain() && !collision.healthy());
		check(!collision.append("must not overwrite the saved prefix\n", true));
		check(pbd::json::read_text(directory / "game-1.partial.jsonl").value == "game_start\ninput-1\nround_start\ninput-2\ngame_end\n");
		// Only the game whose file could not be written goes unrecorded.
		const auto third = directory / "game-3.partial.jsonl";
		collision.close();
		check(collision.open(third) && collision.append("game_start\n", true) && collision.append("game_end\n", true) && collision.close());
		check(collision.drain() && collision.healthy());
		check(pbd::json::read_text(third).value == "game_start\ngame_end\n");
	}
}
