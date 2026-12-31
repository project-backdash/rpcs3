#include "pbd_test.h"
#include "failing_allocations.h"

#include "Emu/PBD/core/stats/pbd_move_capture.h"
#include "Emu/PBD/core/stats/pbd_tick_rows.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <optional>
#include <random>
#include <string>
#include <vector>

using pbd::test::check;

namespace
{
	using namespace pbd::move_capture;
	using row = std::array<u32, 4>;
	using rows = recorder<row>;

	std::vector<row> drain_all(basic_ring<row>& r)
	{
		std::vector<row> out(64), all;
		for (std::size_t n; (n = r.drain(out.data(), out.size())) != 0;)
			all.insert(all.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n));
		return all;
	}

	// A deterministic stand-in for the game: the state a tick leaves depends on every input up to it, as a fighter's
	// does. A row reads `memory`, the state the last executed tick left.
	struct game
	{
		std::vector<u32> inputs;
		u32 memory = 0;
		u32 state_after(u32 tick) const
		{
			u32 state = 0;
			for (u32 t = 0; t <= tick; ++t)
				state = state * 31 + inputs[t] + 7;
			return state;
		}
		// Plays one tick between its session callbacks; its first callback takes the row of the tick before it.
		void play(rows& r, u32 tick)
		{
			const auto sample = [this](u32 ran)
			{
				return row{0, ran, memory, 0};
			};
			r.boundary(tick, sample);
			memory = state_after(tick);
			r.boundary(tick, sample); // the tick's later callback names the same tick
		}
		// The session restores the state at the start of `tick`.
		void restore(rows& r, u32 tick)
		{
			r.restored(tick);
			memory = tick ? state_after(tick - 1) : 0;
		}
	};
} // namespace

PBD_TEST(PbdMoveCapture, OnlyConfirmedTicksWhoseRowIsTakenReachTheWriterInOrder)
{
	rows r(64);
	game g{std::vector<u32>(8, 1)};
	for (u32 tick = 0; tick < 6; ++tick)
		g.play(r, tick);
	check(drain_all(r.rows()).empty(), "nothing is confirmed yet");
	r.confirm(3);
	const auto first = drain_all(r.rows());
	check(first.size() == 3 && first[0][tick_word] == 0 && first[2][tick_word] == 2 && first[2][2] == g.state_after(2),
		"one row per tick, as the tick left the game");
	r.confirm(8); // the inputs are known ahead of the ticks that have run
	check(r.rows().confirmed() == 5, "a tick's row is final only once the tick after it has started");
	const auto rest = drain_all(r.rows());
	check(rest.size() == 2 && rest.back()[tick_word] == 4);
	g.play(r, 6);
	check(r.rows().confirmed() == 6 && drain_all(r.rows()).size() == 1, "the next tick's start makes the row ready");
	check(!r.rows().lost());
}

PBD_TEST(PbdMoveCapture, ARolledBackPredictionNeverCountsAndEachConfirmedTickCountsOnce)
{
	rows r(64);
	game g{std::vector<u32>(13, 1)};
	for (u32 tick = 0; tick < 9; ++tick)
		g.play(r, tick);
	const u32 predicted = g.state_after(6);
	r.confirm(4);
	// The other player's input from tick 4 on differed: the session, at the start of tick 8, restores tick 4 and runs 4
	// to 7 again, then goes on.
	for (u32 tick = 4; tick < 13; ++tick)
		g.inputs[tick] = 2;
	g.restore(r, 4);
	for (u32 tick = 4; tick < 13; ++tick)
		g.play(r, tick);
	r.confirm(12);
	const auto all = drain_all(r.rows());
	check(all.size() == 12, "one row per confirmed tick");
	for (u32 tick = 0; tick < 12; ++tick)
		check(all[tick][tick_word] == tick && all[tick][2] == g.state_after(tick), "the last execution of each tick is kept");
	check(all[6][2] != predicted && !r.rows().lost());
}

PBD_TEST(PbdMoveCapture, RestoringAConfirmedTickOrBeforeTheStartOrOverrunningTheWriterLosesTheCapture)
{
	rows confirmed(16);
	game g{std::vector<u32>(8, 1)};
	for (u32 tick = 0; tick < 4; ++tick)
		g.play(confirmed, tick);
	confirmed.confirm(2);
	g.restore(confirmed, 1);
	check(confirmed.rows().lost());

	rows unstarted(16);
	unstarted.restored(3);
	check(unstarted.rows().lost(), "a restore before any tick was seen");

	rows full(4);
	for (u32 tick = 0; tick < 5; ++tick)
		g.play(full, tick);
	check(!full.rows().lost());
	u32 reads = 0;
	const auto sample = [&](u32 tick)
	{
		++reads;
		return row{0, tick, 0, 0};
	};
	for (u32 tick = 5; tick < 12; ++tick)
		full.boundary(tick, sample);
	check(full.rows().lost(), "a fifth row while the writer took none");
	check(!reads);
	full.confirm(11);
	check(drain_all(full.rows()).size() == 4);
	full.boundary(12, sample);
	check(reads == 1);
}

PBD_TEST(PbdMoveCapture, ARandomRollbackSessionKeepsExactlyTheStraightThroughRows)
{
	std::mt19937 random(20261221);
	u32 corrections = 0;
	for (u32 round = 0; round < 200; ++round)
	{
		constexpr u32 ticks = 400, bound = 8;
		game truth{std::vector<u32>(ticks + 1)};
		for (auto& input : truth.inputs)
			input = random() % 4;
		rows straight(1024);
		for (u32 tick = 0; tick <= ticks; ++tick)
			truth.play(straight, tick);
		straight.confirm(ticks);
		const auto expected = drain_all(straight.rows());

		// The remote input of each tick arrives 0 to `bound` ticks late; until then the session predicts it.
		std::vector<u32> arrival(ticks);
		for (u32 tick = 0; tick < ticks; ++tick)
			arrival[tick] = tick + static_cast<u32>(random() % (bound + 1));
		game used{std::vector<u32>(ticks + 1)};
		used.inputs[ticks] = truth.inputs[ticks];
		rows r(1024);
		std::vector<row> drained, buffer(64);
		u32 confirmed = 0;
		for (u32 now = 0, next = 0; next < ticks || confirmed < ticks; ++now)
		{
			u32 restart = next;
			for (u32 tick = confirmed; tick < next; ++tick)
				if (arrival[tick] <= now && used.inputs[tick] != truth.inputs[tick])
				{
					restart = tick;
					break;
				}
			if (restart < next)
			{
				corrections++;
				used.restore(r, restart);
				for (u32 tick = restart; tick < next; ++tick)
				{
					used.inputs[tick] = arrival[tick] <= now ? truth.inputs[tick] : (tick ? used.inputs[tick - 1] : 0);
					used.play(r, tick);
				}
			}
			else if (next < ticks)
			{
				used.inputs[next] = arrival[next] <= now ? truth.inputs[next] : (next ? used.inputs[next - 1] : 0);
				used.play(r, next);
				next++;
			}
			while (confirmed < next && arrival[confirmed] <= now && used.inputs[confirmed] == truth.inputs[confirmed])
				++confirmed;
			r.confirm(confirmed);
			for (std::size_t n; (n = r.rows().drain(buffer.data(), buffer.size())) != 0;)
				drained.insert(drained.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(n));
		}
		used.play(r, ticks); // the last tick's row is taken when the tick after it starts
		const auto tail = drain_all(r.rows());
		drained.insert(drained.end(), tail.begin(), tail.end());
		check(!r.rows().lost());
		check(drained == expected, "the confirmed rows equal one straight run with the real inputs");
	}
	check(corrections > 1000, "the sessions corrected often");
}

PBD_TEST(PbdMoveCapture, EachLobbySessionIsRecordedToAFileNamedByItsIdAndNoOtherName)
{
	check(trace_name("ABCDEFGHJKLMNPQR-000001") == std::optional<std::string>("ABCDEFGHJKLMNPQR-000001.rows"));
	check(trace_name("warm-0123456789abcdef_x") == std::optional<std::string>("warm-0123456789abcdef_x.rows"));
	for (const char* refused : {"", "..", "a/b", "a\\b", "C:x", "a b", "a.rows"})
		check(!trace_name(refused), "a session id that could leave the folder or rename the file");
	check(!trace_name(std::string(65, 'a')) && trace_name(std::string(64, 'a')), "at most 64 characters");
}

PBD_TEST(PbdMoveCapture, OnlyTheReaderRecordsASessionFromItsStartAndASpectatorNever)
{
	check(!records_from_start("", false, false), "Practice, offline Versus, Arcade and a replay played back record nothing");
	check(records_from_start("saved-game-1", false, false), "the reader's saved game, whole");
	check(!records_from_start("", true, false) && !records_from_start("saved-game-1", true, false), "a spectator records nothing");
	check(!records_from_start("", false, true) && !records_from_start("saved-game-1", false, true),
		"a lobby set or a held game records only from its bind");
	check(!records_from_start("../x", false, false), "a name that could leave the folder");
}

PBD_TEST(PbdMoveCapture, ATickRowCopiesBothFightersFieldsAndNamesTheMoveInItsTable)
{
	namespace tr = pbd::tick_rows;
	std::array<std::uint8_t, tr::actor_bytes> actor{};
	std::array<std::uint8_t, tr::moveset_header_bytes> own{}, running{};
	const auto put16 = [](std::uint8_t* p, std::uint32_t at, std::uint32_t v)
	{
		p[at] = static_cast<std::uint8_t>(v >> 8);
		p[at + 1] = static_cast<std::uint8_t>(v);
	};
	const auto put32 = [&put16](std::uint8_t* p, std::uint32_t at, std::uint32_t v)
	{
		put16(p, at, v >> 16);
		put16(p, at + 2, v & 0xffff);
	};
	put32(actor.data(), 0x0, 0x43480000); // x = 200.0f
	put32(actor.data(), 0x8, 0xc2c80000); // z = -100.0f
	put16(actor.data(), 0xe, 0x8000);     // facing
	put32(actor.data(), 0x50, 0x20000000);
	put32(actor.data(), 0xbc, 0x30000000);
	put32(running.data(), 0x1e0, 0x30001000);
	put32(running.data(), 0x1e4, 900);
	put32(own.data(), 0x1e0, 0x20000400);
	put32(own.data(), 0x1e4, 700);
	put32(actor.data(), 0xc4, 0x30001000 + 5 * 0x4c);
	put16(actor.data(), 0x96, 12);
	put32(actor.data(), 0x6ac, 0x00a00000); // life 160.0
	put16(actor.data(), 0x6bc, 1 << 6);     // holding forward
	actor[0x193] = 1;
	put16(actor.data(), 0x314, 0x8123);     // queued cancel's target
	put16(actor.data(), 0x158, 0x0042);     // running move's target
	actor[0x191] = 3;                       // taken early through the end window
	put16(actor.data(), 0x2d4, 2);          // input lock count
	put32(actor.data(), 0x760, 0x43520000); // ground x = 210.0f, where the body stands
	put32(actor.data(), 0x768, 0xc2c00000); // ground z = -96.0f
	const auto words = tr::fighter(actor.data(), own.data(), running.data());
	check(words[0] == 0x43480000 && words[2] == 0xc2c80000 && (words[3] & 0xffff) == 0x8000, "position and facing");
	check(words[9] == 0x400 && words[10] == 700 && words[11] == 0x1000 && words[12] == 900, "both movesets named by table place and size");
	check(words[14] == 5 && (words[16] & 0xffff) == 12, "the move's index in its table and the frame reached");
	check(words[24] == 0x00a00000 && (words[26] >> 16) == (1 << 6) && ((words[23] >> 8) & 0xff) == 1, "life, held direction, escape match");
	check(words[37] == (0x8123u | 0x42u << 16) && words[38] == (3u | 2u << 16), "both targets, how the move was queued, input lock");
	check(words[39] == 0x43520000 && words[40] == 0xc2c00000, "the body's ground place beside the move's start place");
	check(tr::fighter(actor.data(), nullptr, nullptr)[14] == ~0u, "no moveset read: no move index");
	put32(actor.data(), 0xc4, 0x30001000 + 2);
	check(tr::fighter(actor.data(), own.data(), running.data())[14] == ~0u, "a pointer inside a move is not a move");
	const std::array<std::uint32_t, tr::fact_words> facts{1, 5, 6, 7, 0x44fa0000}; // ground distance 2000.0f
	const std::array<std::array<std::uint32_t, tr::fighter_words>, 2> both{words, words};
	const auto row = tr::make(42, facts, both);
	check(row[1] == 42 && row[2] == 1 && row[5] == 7 && row[6] == 0x44fa0000 && row[tr::head_words + tr::fighter_words] == words[0] &&
		  row.size() == tr::words);
	// The readers of the rows know a row's length by the version its file names.
	check(tr::words == 89 && tr::format_version == 2);
}

PBD_TEST(PbdMoveCapture, ARowIsCompleteOnlyWhenBothFightersAndTheMatchFactsWereRead)
{
	namespace tr = pbd::tick_rows;
	const auto sample_without = [](u32 missing)
	{
		return tr::sample(42, [missing](u32 address, std::uint8_t* out, u32 bytes)
			{
				if (address == missing)
					return false;
				std::fill_n(out, bytes, std::uint8_t{});
				if (address == tr::ground_distance)
				{
					out[3] = 8;
					out[7] = 9;
				}
				return true;
			});
	};
	const auto whole = sample_without(0);
	check(whole && (*whole)[1] == 42 && (*whole)[2] == 9 && (*whole)[6] == 8);
	for (const u32 missing : {pbd::replay_memory::actors, pbd::replay_memory::actors + pbd::replay_memory::actor_stride, tr::ground_distance, tr::phase})
		check(!sample_without(missing), "a row with an unread part passed for a complete one");
}

PBD_TEST(PbdMoveCapture, AdmissionAndRetirementLeaveAllFileWorkToTheWriter)
{
	struct gates
	{
		std::latch opening{1}, allow_open{1}, closing{1}, allow_close{1}, destroyed{1};
		bool drained = false, failed = false;
		std::thread::id writer;
	};
	struct sink
	{
		gates& gate;
		bool available;
		std::stop_source stopping;

		sink(gates& value, bool ok) : gate(value), available(ok) {}
		~sink()
		{
			gate.destroyed.count_down();
		}
		bool open()
		{
			gate.writer = std::this_thread::get_id();
			gate.opening.count_down();
			gate.allow_open.wait();
			return available;
		}
		void drain()
		{
			gate.drained = stopping.stop_requested() && gate.writer == std::this_thread::get_id();
		}
		void abandon() {}
		void close(bool failed)
		{
			gate.failed = failed;
			gate.closing.count_down();
			gate.allow_close.wait();
		}
	};
	for (bool available : {false, true})
	{
		gates gate;
		auto capture = std::make_shared<sink>(gate, available);
		pbd::move_capture::start_writer(capture);
		gate.opening.wait();
		capture->stopping.request_stop();
		capture.reset();
		gate.allow_open.count_down();
		gate.closing.wait();
		const bool owned = !gate.destroyed.try_wait();
		gate.allow_close.count_down();
		gate.destroyed.wait();
		check(owned && gate.writer != std::this_thread::get_id());
		check(gate.drained == available && gate.failed == !available);
	}
}

PBD_TEST(PbdMoveCapture, AWriterThatCannotOpenItsFileStopsTheSampling)
{
	struct sink
	{
		rows game{64};
		std::stop_source stopping;
		std::latch allow_open{1}, closed{1};

		bool open()
		{
			allow_open.wait();
			return false;
		}
		void drain() {}
		void abandon()
		{
			game.abandon();
		}
		void close(bool)
		{
			closed.count_down();
		}
	};
	auto capture = std::make_shared<sink>();
	pbd::move_capture::start_writer(capture);
	u32 sampled = 0, tick = 0;
	const auto play = [&](u32 count)
	{
		for (u32 i = 0; i < count; ++i)
			capture->game.boundary(tick++, [&](u32 ran)
				{
					++sampled;
					return row{0, ran, 0, 0};
				});
	};
	play(4);
	const auto opening = sampled;
	capture->allow_open.count_down();
	capture->closed.wait();
	check(opening == 3, "rows are kept while the file is still opening");
	play(4);
	check(sampled == 3, "the fighters were still read for a file that will never take a row");
}

PBD_TEST(PbdMoveCapture, AMoveFromTheFightersOwnSetReadsItsHeaderOnce)
{
	namespace tr = pbd::tick_rows;
	constexpr u32 set = 0x20000000;
	u32 headers = 0;
	const auto row = tr::sample(42, [&](u32 address, std::uint8_t* out, u32 bytes)
		{
			std::fill_n(out, bytes, std::uint8_t{});
			if (address == set)
				++headers;
			else if (bytes == tr::actor_bytes)
				for (const u32 field : {u32{pbd::actor_field::moveset}, u32{pbd::actor_field::move_moveset}})
					out[field] = static_cast<std::uint8_t>(set >> 24);
			return true;
		});
	check(row && headers == 2, "one header read for each fighter");
	check((*row)[tr::head_words + 10] == (*row)[tr::head_words + 12], "both movesets are named from that read");
}

PBD_TEST(PbdMoveCapture, AnUnreadMovesetHeaderMakesTheRowIncomplete)
{
	namespace tr = pbd::tick_rows;
	for (const unsigned pointers : {1u, 2u, 3u})
	{
		unsigned reads = 0;
		const auto row = tr::sample(42, [&](u32 address, std::uint8_t* out, u32 bytes)
			{
				if (address == 0x20000000)
				{
					++reads;
					return false;
				}
				std::fill_n(out, bytes, std::uint8_t{});
				if (address == pbd::replay_memory::actors)
				{
					if (pointers & 1)
						out[pbd::actor_field::moveset] = 0x20;
					if (pointers & 2)
						out[pbd::actor_field::move_moveset] = 0x20;
				}
				return true;
			});
		check(!row && reads == 1);
	}
}

PBD_TEST(PbdMoveCapture, OnlyTheLastExecutionCanLeaveAGapInTheConfirmedRows)
{
	namespace tr = pbd::tick_rows;
	// Games cover [96,100), [101,105) and [106,110). Lose a moveset between games, in game two or on the last tick.
	for (const u32 missing : {100u, 101u, 102u, 104u, 109u})
	{
		recorder<tr::row> capture{16};
		u32 unread = missing == 100 ? 102 : 100;
		const auto sample = [&unread](u32 ran)
		{
			return tr::sample(ran, [ran, unread](u32 address, std::uint8_t* out, u32 bytes)
				{
					if (address == 0x20000000 && ran == unread)
						return false;
					std::fill_n(out, bytes, std::uint8_t{});
					if (address == pbd::replay_memory::actors)
						out[pbd::actor_field::moveset] = 0x20;
					return true;
				});
		};
		// Correct one unread tick and lose a previously readable one in the same rollback.
		for (u32 tick = 96; tick <= 110; ++tick)
			capture.boundary(tick, sample);
		capture.confirm(100);
		capture.restored(100);
		unread = missing;
		capture.confirm(110);
		for (u32 tick = 100; tick <= 110; ++tick)
		{
			capture.boundary(tick, sample);
			check(capture.rows().confirmed() == tick, "confirmation stopped at a missing row");
		}

		struct file
		{
			std::vector<tr::row> records;
			std::uint64_t write_checked(const tr::row* data, std::uint64_t bytes)
			{
				records.insert(records.end(), data, data + bytes / sizeof(tr::row));
				return bytes;
			}
		} output;
		std::vector<tr::row> batch(3);
		std::uint64_t written = 0;
		check(write_rows(capture, output, batch, written) && written == 13 && output.records.size() == written);
		check(!capture.rows().lost());
		for (u32 i = 0; i < written; ++i)
		{
			const u32 tick = 96 + i;
			check(output.records[i][0] == i && output.records[i][tick_word] == (tick < missing ? tick : tick + 1),
				"the file must have consecutive places and only the final gap in the ticks");
		}
	}
}

PBD_TEST(PbdMoveCapture, AShortWriteCountsWholeRowsAndStopsTheSampling)
{
	// Takes two and a half rows, as a disk that fills does.
	struct full_disk
	{
		std::uint64_t write_checked(const void*, std::uint64_t bytes)
		{
			return std::min<std::uint64_t>(bytes, sizeof(row) * 5 / 2);
		}
	} disk;
	rows game{64};
	u32 sampled = 0, tick = 0;
	const auto play = [&](u32 count)
	{
		for (u32 i = 0; i < count; ++i)
			game.boundary(tick++, [&](u32 ran) -> std::optional<row>
				{
					++sampled;
					if (ran == 1)
						return std::nullopt;
					return row{0, ran, 0, 0};
				});
	};
	play(5);
	game.confirm(4);
	std::vector<row> batch(16);
	std::uint64_t written = 0;
	check(!write_rows(game, disk, batch, written) && written == 2, "rows that are not in the file were counted");
	check(batch[1][0] == 1 && batch[1][tick_word] == 2, "a missing tick took a place on disk");
	const u32 before = sampled;
	play(4);
	check(sampled == before, "the fighters were still read for a file that takes no more");
}

PBD_TEST(PbdMoveCapture, ReaderAdmissionChecksTheNameWithoutBuildingAPath)
{
	const std::string id(64, 'a');
	bool record = false;
	{
		pbd::test::failing_allocations fail;
		record = pbd::move_capture::records_from_start(id, false, false);
	}
	check(record);
}
