#include "pbd_test_directory.h"
#include "Emu/PBD/core/session/pbd_match_summary.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/emulator/session/pbd_match_summary_file.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <sstream>
#include <thread>
#include <vector>

using pbd::test::check;
using namespace pbd::match_summary;

PBD_TEST(PbdMatchSummary, StrictThresholdsAndRoundBreaks)
{
	counter c;
	c.start(1, 2, 3, 4);
	c.boundary(1, 0, true);
	c.boundary(2, 20'000'000, true);
	c.boundary(3, 45'000'000, true);
	c.boundary(4, 78'000'000, true);
	c.boundary(5, 111'000'001, true);
	check(c.over == std::array<std::uint64_t, 3>{3, 2, 1});
	check(c.ticks == 5 && c.intervals == 4 && c.active_ns == 111'000'001);
	c.boundary(6, 130'000'000, false);
	c.boundary(7, 5'000'000'000, true);
	check(c.intervals == 4 && c.last_ns - c.first_ns == 5'000'000'000);
	c.start(2, 5, 6, 7);
	check(c.ticks == 0 && c.over == std::array<std::uint64_t, 3>{});
}

PBD_TEST(PbdMatchSummary, CorrectionReentryKeepsHoldsAndCountsTheFrameOnce)
{
	counter c;
	c.start(1, 2, 3, 4);
	c.boundary(100, 1, true);
	c.hold(5'000'000);
	c.correction(2);
	c.boundary(98, 10'000'000, true);
	c.boundary(100, 30'000'000, true);
	c.hold(2'000'000);
	c.correction_end(25'000'000);
	c.boundary(101, 40'000'001, true);
	check(c.ticks == 2 && c.intervals == 1 && c.over[2] == 1);
	check(c.longest_corrected_ns == 40'000'000 && c.longest_correction_ns == 25'000'000);
	check(c.holds == 2 && c.hold_ns == 7'000'000 && c.longest_hold_ns == 5'000'000);
	for (unsigned depth = 1; depth <= 10; ++depth)
		c.correction(depth);
	c.correction(0);
	check(c.depths == std::array<std::uint64_t, 8>{1, 2, 1, 1, 1, 1, 1, 3});
	c.active = false;
	c.hold(100);
	c.correction(1);
	check(c.holds == 2 && c.depths[0] == 1);
}

PBD_TEST(PbdMatchSummary, EndRowHasExactShapeAndUnavailableValuesStayNull)
{
	counter c;
	c.start(1, 2, 3, 4);
	check(row(c, facts{.build = "test"}, false) ==
		  "{\"schema\":2,\"game\":1,\"completed\":false,\"build\":\"test\",\"stage\":2,\"fighter_rows\":[3,4],"
		  "\"fight_ticks\":0,\"fight_wall_ns\":0,\"fight_intervals\":0,\"fight_active_ns\":0,\"fight_speed_percent\":null,"
		  "\"frames_over_20_25_33_ms\":[0,0,0],\"corrections_depth_1_to_8_plus\":[0,0,0,0,0,0,0,0],"
		  "\"longest_corrected_frame_ns\":0,\"longest_correction_ns\":0,\"prediction_holds\":{\"count\":0,\"total_ns\":0,\"longest_ns\":0},"
		  "\"input_delay\":0,\"automatic_zero\":\"not_requested\",\"rtt_samples\":0,\"rtt_median_us\":null,\"rtt_p95_us\":null,"
		  "\"lead_samples\":0,\"mean_lead_milliticks\":null,\"foreign_first_writes\":0,\"foreign_first_writers\":[],"
		  "\"opponent_input_delay\":null,\"delay_steps\":0,\"delay_min\":0,\"delay_max\":0,\"peer_delay_mismatch\":0,"
		  "\"peer_lead_short\":0,\"phase_delay_forced\":0,\"phase_delay_predrops\":0}");
}

// Each game's row names both seats' delays, the changes this seat made in that game and the range they covered; a game
// without changes covers only the delay it ended at.
PBD_TEST(PbdMatchSummary, DelayChangesAndTheOpponentsDelayAreRecordedPerGame)
{
	counter c;
	c.start(1, 2, 3, 4);
	c.delay_step(2, 1);
	c.delay_step(1, 0);
	c.delay_step(0, 1);
	auto text = row(c, facts{.delay = 1, .build = "test", .opponent_delay = 3u, .delay_mismatch = 2, .lead_short = 1, .forced = 4, .predrops = 5}, true);
	check(text.find("\"opponent_input_delay\":3,\"delay_steps\":3,\"delay_min\":0,\"delay_max\":2,\"peer_delay_mismatch\":2,"
					"\"peer_lead_short\":1,\"phase_delay_forced\":4,\"phase_delay_predrops\":5}") != text.npos);
	c.start(2, 2, 3, 4);
	text = row(c, facts{.delay = 1, .build = "test", .opponent_delay = 3u}, true);
	check(text.find("\"delay_steps\":0,\"delay_min\":1,\"delay_max\":1") != text.npos);
	c.active = false;
	c.delay_step(1, 4);
	check(!c.delay_steps && c.delay_max == 0, "a step outside a game is not counted");
}

PBD_TEST(PbdMatchSummary, SessionRttQuantilesZeroDecisionAndLead)
{
	counter c;
	c.start(1, ~0u, ~0u, ~0u);
	c.boundary(1, 0, true);
	c.lead(-2000);
	c.lead(1000);
	facts f{.automatic = true, .zero_allowed = true, .rtt_count = 128, .build = "a\"b"};
	for (unsigned i = 0; i < 128; ++i)
		f.rtt[i] = 128 - i;
	const auto text = row(c, f, true);
	check(text.find("\"rtt_median_us\":65,\"rtt_p95_us\":122") != text.npos);
	check(text.find("\"mean_lead_milliticks\":-500.000000") != text.npos);
	check(text.find("\"automatic_zero\":\"granted\"") != text.npos);
	check(text.find("\"stage\":null,\"fighter_rows\":[null,null]") != text.npos);
	check(text.find("\"build\":\"a\\\"b\"") != text.npos);
	f.zero_allowed = false;
	check(row(c, f, true).find("\"automatic_zero\":\"refused\"") != text.npos);
	f.zero_allowed = true;
	f.delay = 1;
	check(row(c, f, true).find("\"automatic_zero\":\"not_selected\"") != text.npos);
}

PBD_TEST(PbdMatchSummary, ForeignFirstWritesKeepFirstFourDistinctWritersAndReset)
{
	pbd::foreign_writes::counter foreign;
	foreign.record(1, 0x1000);
	check(foreign.total() == 0);
	foreign.start();
	foreign.record(0x01000008, 0x2000);
	foreign.record(0x01000008, 0x3000);
	foreign.record(42, 0x4000, false);
	foreign.record(42, 0x5000); // Guest and host ids have separate namespaces.
	foreign.record(0x02000001, 0x6000);
	foreign.record(0x01000009, 0x7000);
	foreign.record(0x01000008, 0x8000);
	check(foreign.total() == 7);
	const auto saved = foreign.finish();
	check(saved.count == 7 && saved.writers == 4);
	check(saved.first[0].thread_id == 0x01000008 && saved.first[0].page == 0x2000);
	check(saved.first[1].thread_id == 42 && saved.first[1].page == 0x4000 && !saved.first[1].guest);
	check(saved.first[2].thread_id == 42 && saved.first[2].page == 0x5000 && saved.first[2].guest);
	check(saved.first[3].thread_id == 0x02000001 && saved.first[3].page == 0x6000);
	foreign.record(99, 0x9000);
	check(foreign.total() == 7);
	counter c;
	c.start(1, 2, 3, 4);
	const auto text = row(c, facts{.foreign = saved}, true);
	check(text.find("\"foreign_first_writes\":7,\"foreign_first_writers\":["
					"{\"thread_id\":16777224,\"page\":8192,\"guest_thread\":true},"
					"{\"thread_id\":42,\"page\":16384,\"guest_thread\":false},"
					"{\"thread_id\":42,\"page\":20480,\"guest_thread\":true},"
					"{\"thread_id\":33554433,\"page\":24576,\"guest_thread\":true}]") != text.npos);
	foreign.start();
	check(foreign.total() == 0);
	const auto next = foreign.finish();
	check(next.count == 0 && next.writers == 0 && next.first[0].thread_id == 0);
	foreign.start();
	foreign.record(99, 0xa000);
	const auto third = foreign.finish();
	check(third.count == 1 && third.writers == 1 && third.first[0].thread_id == 99 && third.first[0].page == 0xa000);
}

PBD_TEST(PbdMatchSummary, NoForeignWritesStayZeroAcrossFramesAndGames)
{
	pbd::foreign_writes::counter foreign;
	counter c;
	for (unsigned game = 1; game <= 2; ++game)
	{
		foreign.start();
		c.start(game, 2, 3, 4);
		for (unsigned index = 0; index < 120; ++index)
		{
			c.boundary(index, index * 16'666'667ull, true);
			c.correction(2);
		}
		check(foreign.total() == 0);
		const auto text = row(c, facts{.foreign = foreign.finish()}, true);
		check(text.find("\"foreign_first_writes\":0,\"foreign_first_writers\":[]") != text.npos);
	}
}

PBD_TEST(PbdMatchSummary, FreezeReaderObservesFaultThreadTotalWithoutOwnerPublication)
{
	pbd::foreign_writes::counter foreign;
	foreign.start();
	std::atomic<bool> done{false};
	std::thread fault([&]
		{
			for (unsigned i = 0; i < 20'000; ++i)
				foreign.record(0x01000008, 0x2000);
			done.store(true, std::memory_order_release);
		});
	std::uint64_t previous = 0;
	bool monotonic = true;
	while (!done.load(std::memory_order_acquire))
	{
		const auto current = foreign.total();
		monotonic &= current >= previous && current <= 20'000;
		previous = current;
	}
	fault.join();
	check(monotonic && foreign.total() == 20'000);
	check(foreign.finish().count == 20'000);
}

namespace
{
	std::vector<std::string> summary_lines(const std::filesystem::path& path)
	{
		// The live writer requests DELETE access on Windows, so the reader must share it too.
		fs::file file(pbd::env::to_utf8(path), fs::read);
		check(file, "summary reader must open while the append handle is live");
		// read(std::string&) reads only the string's current size; to_string reads the whole file.
		const std::string contents = file.to_string();
		std::istringstream input(contents);
		std::vector<std::string> rows;
		for (std::string line; std::getline(input, line);)
			rows.push_back(line);
		return rows;
	}
} // namespace

PBD_TEST(PbdMatchSummary, EachFinishedGameIsVisibleBeforeTheHandleCloses)
{
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / "match-summaries.jsonl";
	append_file summaries;
	counter c;
	for (unsigned game = 1; game <= 3; ++game)
	{
		c.start(game, 2, 3, 4);
		const auto text = row(c, {}, true);
		check(summaries.append(path, text));
		const auto saved = summary_lines(path);
		check(saved.size() == game);
		check(saved.back() == text);
		for (unsigned i = 0; i < saved.size(); ++i)
		{
			const auto parsed = pbd::json::json_parser(saved[i]).parse();
			check(parsed.value && parsed.value->find("game")->text == std::to_string(i + 1));
		}
	}
}

PBD_TEST(PbdMatchSummary, AnotherSessionAppendsWithoutReplacingPreviousGames)
{
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / "match-summaries.jsonl";
	counter c;
	std::vector<std::string> expected;
	for (unsigned session = 0; session < 2; ++session)
	{
		append_file summaries;
		for (unsigned game = 1; game <= (session ? 3u : 2u); ++game)
		{
			c.start(game, 2, 3, 4);
			expected.push_back(row(c, {}, true));
			check(summaries.append(path, expected.back()));
		}
	}
	check(summary_lines(path) == expected);
}

PBD_TEST(PbdMatchSummary, AReopenedFragmentCannotConsumeTheNextGame)
{
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / "match-summaries.jsonl";
	const std::string fragment = R"({"game":)";
	check(fs::write_file(pbd::env::to_utf8(path), fs::rewrite, fragment));
	append_file summaries;
	counter c;
	c.start(2, 2, 3, 4);
	check(summaries.append(path, row(c, {}, true)));
	check(!summaries.append(directory.path / "other.jsonl", "{}"));
	check(summaries.append(path, "{}"));
	const auto saved = summary_lines(path);
	check(saved.size() == 3 && saved.front() == fragment && saved.back() == "{}");
	const auto parsed = pbd::json::json_parser(saved[1]).parse();
	check(parsed.value && parsed.value->find("game")->text == "2");
}

PBD_TEST(PbdMatchSummary, AppendFailureIsReported)
{
	const pbd::test::temporary_directory directory;
	append_file summaries;
	check(!summaries.append(directory.path / "missing" / "match-summaries.jsonl", "{}"));
}
