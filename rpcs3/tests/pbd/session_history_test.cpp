#include "pbd_test.h"

#include "Emu/PBD/core/rollback/pbd_update_script.h"
#include "Emu/PBD/core/session/pbd_session_history.h"
#include "Emu/PBD/core/session/pbd_match_summary.h"
#include "Emu/PBD/core/session/pbd_session_trace.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

using pbd::test::check;

PBD_TEST(PbdSessionHistory, AThrowingWriterDisablesTheTrace)
{
	pbd::session_trace::buffer<unsigned, 2> trace;
	check(trace.push([]
		{
			return 1u;
		}));
	trace.consume([](unsigned row) -> bool
		{
			if (row == 1)
				throw std::bad_alloc{};
			return true;
		});
	check(trace.disabled() && !trace.push([]
								  {
									  return 2u;
								  }));
}

PBD_TEST(PbdSessionHistory, EmptyHistoryCanBeReopened)
{
	pbd::session_history::buffer<unsigned, 8> rows(0);
	rows.fill(42);
	check(!rows.contains(0));
	rows.resize(8);
	check(rows[0] == 42 && rows.claim(0) == 42);
}

PBD_TEST(PbdSessionHistory, ALongSessionKeepsItsRowsInOneAllocation)
{
	using history = pbd::session_history::buffer<std::int32_t, 65536>;
	history arrivals;
	arrivals.fill(-1);
	const auto* allocation = &arrivals.claim(0);
	for (std::uint32_t tick = 0; tick < 720000; ++tick)
	{
		check(arrivals.claim(tick) == -1, "new input inherited an old arrival");
		arrivals.claim(tick) = static_cast<std::int32_t>(tick);
		if (tick)
			check(arrivals[tick - 1] == static_cast<std::int32_t>(tick - 1), "previous input lost");
		check(arrivals.contains(tick), "current input identity missing");
		if (tick >= 65536)
			check(!arrivals.contains(tick - 65536), "expired input identity survived reuse");
	}
	arrivals.resize(72000);
	check(arrivals.size() == 72000, "logical extent changed with physical capacity");
	arrivals.resize(0x7fff0000u);
	check(arrivals.size() == 0x7fff0000u && &arrivals.claim(0) == allocation, "continuous history grew its physical allocation");
}

PBD_TEST(PbdSessionHistory, RowsAreReusedAndDatagramsRefusedAtTheirExactAge)
{
	using history = pbd::session_history::buffer<std::int32_t, 65536>;
	check(!history::reclaimable(65536, 0), "writer-owned row was recyclable");
	check(history::reclaimable(65536, 1), "retired row was not recyclable");
	check(!history::reclaimable(70000, 4464), "writer retirement boundary is inclusive");
	check(history::reclaimable(70000, 4465), "writer retirement boundary was lost");
	check(!history::retained(0, 65536), "stale datagram was admitted");
	check(history::retained(1, 65536), "retained datagram was rejected");
	check(history::retained(0xffffffffu, 0xffffffffu), "retention arithmetic overflowed");
}

PBD_TEST(PbdSessionHistory, ReadingARowNeverChangesItsTick)
{
	pbd::session_history::buffer<std::uint16_t, 16> inputs;
	inputs.claim(0) = 123;
	const auto& published = inputs;
	check(published[0] == 123 && inputs.contains(0), "published read changed the row identity");
	check(inputs[16] == 0 && inputs.contains(0), "a read cleared the row of an older tick");
	check(inputs.claim(16) == 0 && !inputs.contains(0), "new input retained an old controller mask");
}

PBD_TEST(PbdSessionHistory, AnInputScriptKeepsChangesBeyondTheRing)
{
	std::istringstream script("DR2026_UPDATE_TAPE 1\ncount 72000\n0 0 0\n65535 1 2\n70000 3 4\n71000 0 0\n");
	const auto input_sequence = pbd::parse_update_script(script);
	check(input_sequence.size() == 72000 && input_sequence[65535].p1 == 1 && input_sequence[70000].p2 == 4 &&
			  input_sequence[71000].p1 == 0,
		"input script did not preserve changes beyond 65535");
}

PBD_TEST(PbdSessionHistory, ARefusedInputScriptNamesAReasonCodeApartFromItsSentence)
{
	std::istringstream script("NOT_A_TAPE\n");
	std::string code;
	try
	{
		pbd::parse_update_script(script);
	}
	catch (const pbd::update_script_error& error)
	{
		code = error.code;
	}
	check(code == "update_tape_header_invalid", "the launcher reads only lowercase reason codes");
}

PBD_TEST(PbdSessionHistory, AReadOnlyViewSeesOnlyTheRowsOfItsOwnTick)
{
	pbd::session_history::buffer<std::int32_t, 16> arrivals;
	arrivals.fill(-1);
	const auto& view = arrivals;
	check(view[3] == -1, "a tick that never arrived read as an arrival at boundary 0");
	arrivals.claim(3) = 7;
	check(view[3] == 7, "an arrival was lost");
	check(view[19] == -1, "a later tick read the arrival of an older tick in its slot");
	arrivals.claim(19) = 21;
	check(view[19] == 21 && view[3] == -1, "a reused slot still answered for its older tick");
	pbd::session_history::buffer<std::uint16_t, 16> words;
	words.claim(2) = 0x2000;
	const auto& sent = words;
	check(sent[2] == 0x2000 && sent[18] == 0, "a word was read for a tick that holds none");
}

PBD_TEST(PbdSessionHistory, FiniteReplayRetainsEarlyAndLateRowsThroughTheContinuationTail)
{
	using history = pbd::session_history::buffer<pbd::update_inputs, 65536>;
	const auto extent = pbd::replay_standby::history_extent;
	std::istringstream script("DR2026_UPDATE_TAPE 1\ncount " + std::to_string(extent) +
							  "\n0 64 32\n65536 16 8\n99999 4 2\n100000 0 0\n");
	const auto tape = pbd::parse_update_script(script);
	history rows(0);
	rows.resize(tape.size(), true);
	for (std::uint32_t index = 0; index < tape.size(); ++index)
		rows.claim(index) = tape[index];
	for (const auto index : {0u, 65535u, 65536u, 70000u, 99999u, 100000u, extent - 1})
	{
		check(rows.contains(index), "finite playback discarded a restorable input row");
		check(rows[index].p1 == tape[index].p1 && rows[index].p2 == tape[index].p2,
			"late playback overwrote an earlier recorded input");
	}
	rows.claim(99999) = {};
	check(rows[70000].p1 == 16 && rows[70000].p2 == 8 && rows[0].p1 == 64,
		"replacing a late row changed an earlier retained input");
	rows.resize(tape.size());
	rows.claim(0) = {1, 2};
	rows.claim(65536) = {4, 8};
	check(!rows.contains(0) && rows[65536].p1 == 4, "online history stopped using its bounded ring");
}

PBD_TEST(PbdSessionTrace, TheWriterTakesOwnershipOfAQueuedSummaryBeforeReleasingItsSlot)
{
	using summary = std::shared_ptr<const std::string>;
	pbd::session_trace::buffer<summary, 1> pending;
	check(pending.push([]
		{
			return std::make_shared<const std::string>("one");
		}));
	unsigned delivered = 0;
	pending.consume([&](const summary& row)
		{
			check(++delivered == 1);
			check(row.use_count() == 1, "the freed slot still holds a copy");
			check(pending.push([]
				{
					return std::make_shared<const std::string>("two");
				}));
			check(*row == "one");
			return true;
		});
	pending.consume([&](const summary& row)
		{
			check(++delivered == 2 && row.use_count() == 1 && *row == "two");
			return true;
		});
	check(delivered == 2);
}

PBD_TEST(PbdSessionTrace, OnlyAnUnwrittenSummaryCanBeAppendedAgain)
{
	using pbd::match_summary::append_result;
	pbd::session_trace::buffer<unsigned, 6> pending;
	for (unsigned i = 0; i < 6; ++i)
		check(pending.push([i]
			{
				return i;
			}));
	std::array<unsigned, 6> writes{}, flushes{};
	pending.consume([&](unsigned row)
		{
			return pbd::match_summary::store_row([&]
				{
					++writes[row];
					if (row == 0 && writes[row] < 3)
						return append_result::unwritten;
					if (row == 1)
						return append_result::partial;
					if (row == 2)
						return append_result::unwritten;
					if (row == 4)
						throw std::bad_alloc{};
					return append_result::complete;
				},
				[&]
				{
					++flushes[row];
					return row != 3 && (row != 0 || flushes[row] == 2);
				});
		},
		pbd::session_trace::write_failure::drop_row);
	check(writes == std::array<unsigned, 6>{3, 1, 3, 1, 1, 1});
	check(flushes == std::array<unsigned, 6>{2, 0, 0, 3, 0, 1});
	check(pending.dropped() == 4 && !pending.disabled());
}

PBD_TEST(PbdSessionTrace, AFailedSummaryCannotPublishAPartialRowOrLoseTheNextSlot)
{
	pbd::session_trace::buffer<std::string, 1> pending;
	check(!pending.push([]() -> std::string
		{
			throw std::bad_alloc{};
		}));
	check(pending.dropped() == 1 && !pending.disabled());
	check(pending.push([]
		{
			return std::string("next");
		}));
	std::string saved;
	pending.consume([&](const std::string& row)
		{
			saved = row;
			return true;
		});
	check(saved == "next");
}

PBD_TEST(PbdSessionTrace, SlowAndFailedStorageNeverOwnsReusedHistory)
{
	struct row
	{
		unsigned index;
		std::array<unsigned, 8> values;
	};
	pbd::session_trace::buffer<row, 2> trace;
	row original{1, {17}};
	unsigned captures = 0;
	const auto capture = [&]
	{
		++captures;
		return original;
	};
	check(trace.push(capture) && trace.push(capture), "trace did not accept its bounded window");
	std::promise<void> entered, release;
	auto resume = release.get_future();
	bool intact = false;
	std::thread writer([&]
		{
			trace.consume([&](const row& captured)
				{
					entered.set_value();
					resume.wait();
					intact = captured.index == 1 && captured.values[0] == 17;
					return false; // The diagnostic file returned a short write.
				});
		});
	if (entered.get_future().wait_for(std::chrono::seconds(10)) != std::future_status::ready)
	{
		release.set_value();
		writer.join();
		check(false, "trace consumer never entered the writer");
	}
	original.values[0] = 999;
	const bool admitted = trace.push(capture);
	const bool bounded = !trace.push(capture);
	release.set_value();
	writer.join();
	check(intact && admitted && bounded, "a stalled trace writer held or observed reused game storage");
	check(captures == 3 && trace.dropped() == 1, "a full trace prepared or miscounted a dropped row");
	check(trace.disabled() && !trace.push(capture) && trace.dropped() == 2, "failed diagnostics did not disable themselves with counted loss");
	check(captures == 3, "a disabled trace still prepared the snapshot");
	unsigned writes = 0;
	trace.consume([&](const row&)
		{
			++writes;
			return true;
		});
	check(!writes, "failed diagnostic output was retried on the game path");
}
