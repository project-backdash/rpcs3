#include "pbd_test_directory.h"
#include "release_on_exit.h"
#include <array>
#include <string_view>

#include "Emu/PBD/core/replay/pbd_replay_journal.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <future>
#include <latch>
#include <mutex>
#include <thread>
#include <vector>

using pbd::test::check;

PBD_TEST(PbdReplayJournal, ShutdownIncludesAnInitializerAlreadyInsideCapture)
{
	const pbd::test::temporary_directory scratch;
	const auto path = scratch.path / "game-1.partial.jsonl";
	pbd::replay::journal output;
	output.start();
	std::mutex capture;
	std::unique_lock initializer(capture);
	std::latch entered{1};
	bool closed = false, drained = false;
	std::thread shutdown([&]
		{
			entered.count_down();
			drained = output.finish(capture, [&]
				{
					closed = true;
					output.close();
				});
		});
	entered.wait();
	const bool started = !closed && output.open(path) && output.append("game_start\n", true);
	initializer.unlock();
	shutdown.join();
	check(started && closed && drained && !output);
	check(pbd::json::read_text(path).value == "game_start\n");
}

PBD_TEST(PbdReplayJournal, AStalledWriterCannotHoldShutdownOrDestruction)
{
	using namespace std::chrono_literals;
	const pbd::test::temporary_directory scratch;
	const auto missing = scratch.path / "absent" / "game.partial.jsonl";
	std::promise<void> resume;
	auto shutdown = std::async(std::launch::async, [missing, release = resume.get_future().share()]
		{
			auto parked = std::make_shared<std::promise<void>>();
			pbd::replay::journal output;
			output.start([parked, release](std::uint32_t, const char*)
				{
					parked->set_value();
					release.wait();
				});
			if (!output.open(missing) || parked->get_future().wait_for(5s) != std::future_status::ready)
				return false;
			std::mutex capture;
			return !output.finish(capture, [&]
				{
					output.close();
				});
		});
	const auto finished = shutdown.wait_for(10s);
	resume.set_value();
	check(shutdown.get() && finished == std::future_status::ready, "shutdown returned while the writer was still parked");
}

PBD_TEST(PbdReplayJournal, AQueuedFailureBelongsToItsOwnGameEvenAfterTheNextOpen)
{
	const pbd::test::temporary_directory scratch;
	const auto missing = scratch.path / "absent" / "game.partial.jsonl";
	const auto saved = scratch.path / "game-3.partial.jsonl";
	struct reports
	{
		std::latch blocked{1}, resume{1};
		std::array<std::pair<std::uint32_t, std::string_view>, 2> errors{};
		std::size_t count = 0;
	};
	const auto seen = std::make_shared<reports>();
	pbd::replay::journal output;
	output.start([seen](std::uint32_t game, const char* error)
		{
			if (seen->count < seen->errors.size())
				seen->errors[seen->count] = {game, error};
			++seen->count;
			if (game == 1)
			{
				seen->blocked.count_down();
				seen->resume.wait();
			}
		});
	pbd::test::release_on_exit unblock([&]
		{
			seen->resume.count_down();
		});
	check(output.open(missing, 1));
	seen->blocked.wait();
	const bool queued = output.close() && output.open(missing, 2) && output.append("lost\n", true) && output.close() &&
	                    output.open(saved, 3) && output.append("saved\n", true) && output.close();
	unblock.finish();
	check(queued && output.drain() && output.healthy());
	check(seen->count == 2 && seen->errors[0].first == 1 && seen->errors[1].first == 2);
	check(seen->errors[0].second == "replay_journal_open_failed" && seen->errors[1].second == seen->errors[0].second);
	check(pbd::json::read_text(saved).value == "saved\n");
}

PBD_TEST(PbdReplayJournal, KeepsRoundBarriersAndConsecutiveGamesOnTheWriter)
{
	const pbd::test::temporary_directory scratch;
	const auto& directory = scratch.path;
	{
		pbd::replay::journal output;
		output.start();
		const auto first = directory / "game-1.partial.jsonl", second = directory / "game-2.partial.jsonl";
		check(!output.taking());
		check(output.open(first) && output.taking());
		check(output.append("game_start\n", true));
		check(output.append("input-1\n", false));
		check(output.append("round_start\n", true));
		check(output.append("input-2\n", false));
		check(output.append("game_end\n", true));
		check(output.close() && output.open(second));
		check(output.append("next_game_start\n", true) && output.close());
		check(!output.taking() && output.healthy(), "a closed game still asks for rows");
		check(output.drain() && output.healthy());
		check(pbd::json::read_text(first).value == "game_start\ninput-1\nround_start\ninput-2\ngame_end\n");
		check(pbd::json::read_text(second).value == "next_game_start\n");
	}
	{
		pbd::replay::journal collision;
		collision.start();
		check(collision.open(directory / "game-1.partial.jsonl"));
		check(!collision.drain() && !collision.healthy() && !collision.taking());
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

PBD_TEST(PbdReplayJournal, TheLastGameClosesAtItsExclusiveExitWithoutAnotherInput)
{
	for (const bool prefix_first : {false, true})
	{
		const pbd::test::temporary_directory scratch;
		const auto path = scratch.path / "last.partial.jsonl";
		pbd::replay::journal output;
		output.start();
		check(output.open(path) && output.append("game_start\n", true));
		const auto finish = [&](unsigned next, unsigned exit)
		{
			return output.finish_game(next, exit, [&] { return output.append("game_end\n", true); });
		};
		check(finish(129, ~0u) && output.taking());
		if (!prefix_first)
			check(finish(129, 130) && output.taking());
		check(output.append("input-129\n", false));
		check(finish(130, prefix_first ? ~0u : 130) && output.taking() == prefix_first);
		check(finish(130, 130) && !output.taking());
		check(finish(130, 130) && output.drain());
		check(pbd::json::read_text(path).value == "game_start\ninput-129\ngame_end\n");
	}
}
