#include "pbd_test.h"

#include "Emu/PBD/core/rollback/pbd_undo_restore.h"
#include "Emu/PBD/core/rollback/pbd_apply_checkpoint.h"
#include "Emu/PBD/core/rollback/pbd_checkpoint_write_plan.h"
#include "Emu/PBD/core/rollback/pbd_rewind_ranges.h"
#include "Emu/PBD/core/replay/pbd_page_journal.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"

#include <thread>
#include <atomic>
#include <chrono>
#include <algorithm>
#include <array>
#include <cstdint>
#include <random>
#include <string_view>
#include <vector>

using pbd::test::check;
using pbd::undo_restore::plan;

PBD_TEST(PbdUndoRestore, UndoNeedsOneIndependentlyProtectedPagePerJournalEntry)
{
	using pbd::undo_restore::supports_page_protection;
	check(supports_page_protection(4096));
	for (const long bytes : {-1L, 0L, 2048L, 4095L, 4097L, 16384L, 65536L})
		check(!supports_page_protection(bytes));
}

PBD_TEST(PbdUndoRestore, WriterPausesOnlyAfterDrainingTheRequestedRows)
{
	pbd::undo_restore::writer_pause pause;
	pause.request(5);
	pause.pause_if_drained(4);
	check(!pause.ready());
	pause.release();
	pause.pause_if_drained(5);
	pause.request(0);
	std::atomic<bool> rewound = false;
	bool observed = false;
	std::thread worker([&]
		{
			pause.pause_if_drained(0);
			observed = rewound.load(std::memory_order_relaxed);
		});
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!pause.ready() && std::chrono::steady_clock::now() < until)
		std::this_thread::yield();
	const bool parked = pause.ready();
	rewound.store(true, std::memory_order_relaxed);
	pause.release();
	worker.join();
	check(parked && observed);
}

PBD_TEST(PbdUndoRestore, DisposableRewindAcknowledgesBeforeAnyDiskWrite)
{
	for (const bool disposable : {false, true})
	{
		bool acknowledged = false;
		const bool written = pbd::undo_restore::publish_rewind(disposable, [&]
			{
				acknowledged = true;
			},
			[&]
			{
				check(acknowledged == disposable);
				return false;
			});
		check(!written && acknowledged == disposable);
	}
}

namespace
{
	struct restore_fault
	{
		std::string_view failure;
		struct
		{
			bool started = false;
		} restored{};
		bool terminal = false, host_restored = false, writer_rewound = false, inputs_resumed = false, bridge_started = false;
		std::vector<std::uint8_t> memory = std::vector<std::uint8_t>(8192, 0x55);
		bool lifecycle_changed = false; // by another thread of the game, during the wait
		bool waited = false;
		bool check_anchor()
		{
			return failure != "anchor" && !lifecycle_changed;
		}
		bool plan_journal()
		{
			return failure != "journal";
		}
		bool wait_restore_ready()
		{
			waited = true;
			lifecycle_changed = failure == "changed_while_waiting";
			return failure != "busy";
		}
		bool restore_memory()
		{
			if (failure == "voice")
				return false;
			restored.started = true;
			const std::vector<std::uint32_t> pages{0x1000, 0x2000};
			std::vector<std::uint8_t> saved(8192, 0xa7);
			pbd::checkpoint_memory::write_plan writes;
			writes.build(pages);
			std::uint64_t written = 0;
			const bool ok = writes.write_pages_except(pages, saved, written,
				[&](std::uint32_t address, std::span<const std::uint8_t> bytes)
				{
					const std::size_t offset = address - 0x1000;
					const auto count = failure == "partial_write" ?
				                           std::min(bytes.size(), offset < 4096 ? 4096 - offset : 0) :
				                           bytes.size();
					std::copy_n(bytes.begin(), count, memory.data() + offset);
					return count == bytes.size();
				});
			if (!ok)
				return false;
			if (failure == "readback")
				memory.back() ^= 1;
			return memory == saved;
		}
		bool restore_host_state()
		{
			host_restored = true;
			return failure != "host";
		}
		bool rewind_record_writer()
		{
			writer_rewound = true;
			return failure != "writer_timeout";
		}
		bool discard_future_history()
		{
			return failure != "history";
		}
		void resume_input_capture()
		{
			inputs_resumed = true;
		}
		void start_restore_bridge()
		{
			bridge_started = true;
		}
		void stop_failed_restore()
		{
			terminal = true;
		}
	};
} // namespace

PBD_TEST(PbdUndoRestore, OnlyTheSameBusyLocksCanSkipTheNextPeerWait)
{
	using namespace std::chrono_literals;
	pbd::undo_restore::lock_wait<2> locks;
	locks.busy.rows[0] = {42, 3, 4};
	locks.busy.count = 1;
	check(locks.limit(true) == 30ms);
	locks.force_restore();
	check(locks.limit(true) == 0ms);
	check(locks.limit(false) == 30ms);

	locks.busy.rows[1] = {43, 0, 2};
	locks.busy.count = 2;
	check(locks.limit(true) == 30ms);
	locks.busy.count = 1;
	check(locks.limit(true) == 0ms);
	locks.busy.rows[0][2] = 5;
	check(locks.limit(true) == 30ms);
	locks.busy.rows[0] = {42, 4, 4};
	check(locks.limit(true) == 30ms);
}

PBD_TEST(PbdUndoRestore, TheFirstWaitCannotMatchAnEmptyReport)
{
	using namespace std::chrono_literals;
	pbd::undo_restore::lock_wait<2> locks;
	// A probe can fail on a lock that is free again by the time its owner is read.
	check(locks.limit(true) == 30ms, "no earlier restore went ahead of these locks");
	locks.force_restore();
	check(locks.limit(true) == 0ms);
	check(locks.limit(false) == 30ms);
}

PBD_TEST(PbdUndoRestore, LocksThatWereFreeInBetweenAreWaitedForAgain)
{
	using namespace std::chrono_literals;
	pbd::undo_restore::lock_wait<2> locks;
	locks.busy.rows[0] = {42, 3, 4};
	locks.busy.count = 1;
	locks.observe(false);
	locks.force_restore();
	locks.observe(false);
	check(locks.limit(true) == 0ms, "the same locks never became free");

	locks.observe(true);
	check(locks.free);
	locks.observe(false);
	check(!locks.free && locks.limit(true) == 30ms);
}

PBD_TEST(PbdUndoRestore, RefusalsBeforeAnyGuestWriteKeepTheCurrentBoundaryUsable)
{
	for (const auto failure : {"anchor", "journal", "busy", "changed_while_waiting", "voice"})
	{
		restore_fault steps{failure};
		check(!pbd::undo_restore::restore_anchor(steps));
		check(!steps.restored.started && !steps.terminal);
		check(steps.waited == (steps.failure != "anchor"), "a moment that is gone needs no wait");
		check(!steps.host_restored && !steps.writer_rewound && !steps.inputs_resumed && !steps.bridge_started);
		check(std::all_of(steps.memory.begin(), steps.memory.end(), [](auto byte)
			{
				return byte == 0x55;
			}));
	}
}

PBD_TEST(PbdUndoRestore, PartialWritesReadbackAndWriterFailuresCannotResumeGuestInputs)
{
	for (const auto failure : {"partial_write", "readback", "host", "writer_timeout", "history"})
	{
		restore_fault steps{failure};
		check(!pbd::undo_restore::restore_anchor(steps));
		check(steps.restored.started && steps.terminal);
		check(!steps.inputs_resumed && !steps.bridge_started);
		check(steps.memory.front() == 0xa7);
		check(steps.memory.back() == (steps.failure == "partial_write" ? 0x55 : steps.failure == "readback" ? 0xa6 :
																											  0xa7));
		check(steps.host_restored == (steps.failure != "partial_write" && steps.failure != "readback"));
		check(steps.writer_rewound == (steps.failure == "writer_timeout" || steps.failure == "history"));
	}
	// The same transaction serves rewind, Retry and Return; only a complete restore admits its bridge.
	restore_fault steps{};
	check(pbd::undo_restore::restore_anchor(steps));
	check(!steps.terminal && steps.host_restored && steps.writer_rewound && steps.inputs_resumed && steps.bridge_started);
}

PBD_TEST(PbdCheckpointMemory, PublicCapturePreservesLiveVoiceHandlesInStaticAndUndoRestores)
{
	const std::vector<std::uint32_t> pages{0x106d4000, 0x4000a000};
	pbd::checkpoint_memory::write_plan restore;
	std::vector<std::pair<std::uint64_t, std::uint64_t>> exclusions;
	for (const auto& [begin, end] : pbd::game_address::checkpoint_exclusions)
		exclusions.emplace_back(begin, end);
	restore.build(pages, exclusions);
	std::vector<std::uint8_t> snapshot(8192, 0x11), memory(8192, 0x77);
	const auto write = [&](std::uint32_t address, std::span<const std::uint8_t> bytes)
	{
		const auto slot = address >= pages[1] ? 1u : 0u;
		const auto offset = address - pages[slot];
		check(offset + bytes.size() <= 4096);
		std::copy(bytes.begin(), bytes.end(), memory.begin() + slot * 4096 + offset);
		return true;
	};
	const auto check_live = [&]
	{
		check(memory[0x608] == 0x77 && memory[0x60f] == 0x77);
		check(memory[4096 + 0x7d4] == 0x77 && memory.back() == 0x77);
		check(memory[0x610] == 0x11 && memory[4096 + 0x7d3] == 0x11);
	};
	std::uint64_t written = 0, excluded = 0;
	check(restore.write_pages_except(pages, snapshot, written, write));
	check_live();
	memory.assign(8192, 0x77);
	for (std::size_t slot = 0; slot < pages.size(); ++slot)
		check(restore.write_page_except_ranges(pages[slot], snapshot.data() + slot * 4096, excluded, write));
	check_live();
}

PBD_TEST(PbdCheckpointMemory, EveryRewindLeavesTheGeometryQueueWithItsWorker)
{
	constexpr std::uint32_t begin = 0x10742880, end = 0x10749948;
	constexpr std::uint32_t first = 0x10742000, limit = 0x1074a000;
	// One page of links reaches a rewind only through the undo journal.
	std::vector<std::uint32_t> pages;
	for (const auto page : pbd::replay_capture::static_checkpoint_pages())
		if (first <= page && page < limit)
			pages.push_back(page);
	check(pages.size() == 7 && std::find(pages.begin(), pages.end(), 0x10747000u) == pages.end());

	pbd::checkpoint_memory::write_plan restore;
	restore.build(pages);
	std::vector<std::uint8_t> snapshot(pages.size() * 4096, 0x11), memory(limit - first, 0x77);
	const auto write = [&](std::uint32_t address, std::span<const std::uint8_t> bytes)
	{
		if (address < first || address + bytes.size() > limit)
			return false;
		std::copy(bytes.begin(), bytes.end(), memory.begin() + (address - first));
		return true;
	};
	const auto check_live = [&]
	{
		check(memory[begin - first - 1] == 0x11 && memory[end - first] == 0x11);
		check(std::all_of(memory.begin() + (begin - first), memory.begin() + (end - first),
				  [](auto byte)
				  {
					  return byte == 0x77;
				  }),
			"rewind wrote to the live geometry queue");
	};
	std::uint64_t written = 0, excluded = 0;
	check(restore.write_pages_except(pages, snapshot, written, write));
	check_live();
	check(written == (begin - first) + (limit - end));
	std::fill(memory.begin(), memory.end(), 0x77);
	for (auto page = first; page < limit; page += 4096)
		check(restore.write_page_except_ranges(page, snapshot.data(), excluded, write));
	check_live();
	check(excluded == end - begin);
}

PBD_TEST(PbdUndoRestore, KeepsTheOldestPreimageAndTheOrderOfFinalWrites)
{
	plan restore;
	const std::array<std::uint32_t, 4> first{0x1000, 0x2000, 0x1000, 0xfffff000};
	const std::array<std::uint32_t, 3> later{0x2000, 0x3000, 0x1000};
	check(restore.append(8, first));
	check(restore.append(9, later));
	const auto copies = restore.copies();
	check(restore.candidates() == 7 && copies.size() == 4);
	check(copies[0].journal == 8 && copies[0].slot == 0 && copies[0].address == 0x1000);
	check(copies[1].journal == 8 && copies[1].slot == 1 && copies[1].address == 0x2000);
	check(copies[2].journal == 8 && copies[2].slot == 3 && copies[2].address == 0xfffff000);
	check(copies[3].journal == 9 && copies[3].slot == 1 && copies[3].address == 0x3000);
	// Reuse and ring wrap must not retain the previous correction's page marks.
	restore.clear();
	check(restore.append(0, later));
	check(restore.candidates() == 3 && restore.copies().size() == 3);
	check(restore.copies()[0].journal == 0);
	const std::array<std::uint32_t, 1> malformed{0x1001};
	check(!restore.append(1, malformed));
	check(restore.candidates() == 3 && restore.copies().size() == 3);
}

PBD_TEST(PbdUndoRestore, AReservedPlanNeverMovesWhileJournalsAreAdded)
{
	plan restore;
	restore.reserve(3);
	for (std::uint32_t correction = 0; correction < 2; ++correction)
	{
		restore.clear();
		check(restore.append(0, std::array<std::uint32_t, 1>{0x1000}));
		const auto* const first = restore.copies().data();
		check(restore.append(1, std::array<std::uint32_t, 2>{0x2000, 0x3000}));
		check(restore.copies().size() == 3 && restore.copies().data() == first, "a correction's plan grew during the restore");
	}
}

PBD_TEST(PbdUndoRestore, FullAndUniqueRewindsProduceTheSameBytesWithExclusions)
{
	using page = std::array<std::uint8_t, 4096>;
	struct journal
	{
		std::vector<std::uint32_t> pages;
		std::vector<page> bytes;
	};
	std::mt19937 random(0x52455744);
	plan restore;
	for (std::uint32_t trial = 0; trial < 96; ++trial)
	{
		// Different footprints, empty intervals and repeated writes within a remapped page are all retained.
		std::array<journal, 8> history;
		for (std::uint32_t tick = 0; tick < history.size(); ++tick)
		{
			auto& e = history[tick];
			const auto count = random() % 32;
			for (std::uint32_t slot = 0; slot < count; ++slot)
			{
				e.pages.push_back(static_cast<std::uint32_t>((1 + random() % 16) * 4096));
				e.bytes.emplace_back();
				for (auto& byte : e.bytes.back())
					byte = static_cast<std::uint8_t>(random());
			}
		}
		std::array<page, 16> full{}, unique{};
		for (auto& bytes : full)
			bytes.fill(0xc7);
		unique = full;
		const auto write = [](auto& image, std::uint32_t address, const page& bytes)
		{
			auto& target = image[address / 4096 - 1];
			for (std::size_t offset = 0; offset < bytes.size(); ++offset)
			{
				// Excluded device/foreign spans stay live even when a page has several saved versions.
				if ((offset >= 17 && offset < 32) || (offset >= 271 && offset < 275) || offset >= 4090)
					continue;
				target[offset] = bytes[offset];
			}
		};
		std::vector<std::uint32_t> final_write_order;
		for (std::size_t tick = history.size(); tick-- > 0;)
		{
			const auto& e = history[tick];
			for (std::size_t slot = e.pages.size(); slot-- > 0;)
			{
				write(full, e.pages[slot], e.bytes[slot]);
				std::erase(final_write_order, e.pages[slot]);
				final_write_order.push_back(e.pages[slot]);
			}
		}
		restore.clear();
		for (std::uint32_t tick = 0; tick < history.size(); ++tick)
			check(restore.append(tick, history[tick].pages));
		std::vector<std::uint32_t> actual_order;
		const auto copies = restore.copies();
		for (auto copy = copies.rbegin(); copy != copies.rend(); ++copy)
		{
			write(unique, copy->address, history[copy->journal].bytes[copy->slot]);
			actual_order.push_back(copy->address);
		}
		check(full == unique);
		check(actual_order == final_write_order);
		check(copies.size() <= restore.candidates());
		for (const auto& bytes : unique)
			check(bytes[17] == 0xc7 && bytes[274] == 0xc7 && bytes[4095] == 0xc7);
	}
}

PBD_TEST(PbdCheckpointMemory, StaticAndUndoWritesPreserveExcludedLiveBytes)
{
	using pbd::checkpoint_memory::write_plan;
	const std::vector<std::uint32_t> pages{0x1000, 0x2000};
	std::vector<std::uint8_t> image(8192, 0xa7), memory(8192, 0x55);
	write_plan restore, other_session;
	restore.build(pages, {{0x1ff0, 0x2010}, {0x1800, 0x1a00}, {0x1880, 0x1900}});
	other_session.build(pages, {{0x1000, 0x3000}});
	const auto write = [&](std::uint32_t address, std::span<const std::uint8_t> bytes)
	{
		check(address >= 0x1000 && address + bytes.size() <= 0x3000);
		std::copy(bytes.begin(), bytes.end(), memory.begin() + (address - 0x1000));
		return true;
	};
	const auto excluded = [](std::uint32_t address)
	{
		return (address >= 0x1800 && address < 0x1a00) || (address >= 0x1ff0 && address < 0x2010);
	};
	std::uint64_t written = 0;
	check(restore.write_pages_except(pages, image, written, write));
	check(written == 8192 - 512 - 32);
	for (std::uint32_t offset = 0; offset < memory.size(); ++offset)
		check(memory[offset] == (excluded(0x1000 + offset) ? 0x55 : 0xa7));
	const auto static_result = memory;
	std::fill(memory.begin(), memory.end(), 0x55);
	std::uint64_t skipped = 0;
	for (std::size_t slot = 0; slot < pages.size(); ++slot)
		check(restore.write_page_except_ranges(pages[slot], image.data() + slot * 4096, skipped, write));
	check(memory == static_result && skipped == 512 + 32);
	written = 0;
	check(other_session.write_pages_except(pages, image, written, write) && written == 0);
	check(!restore.write_pages_except(pages, image, written, [](auto, auto)
		{
			return false;
		}));
	// A plan built again keeps nothing of the last one, and one that was never built refuses instead of writing over live bytes.
	written = 0;
	other_session.build(pages);
	check(other_session.write_pages_except(pages, image, written, write) && written == 8192);
	std::fill(memory.begin(), memory.end(), 0x55);
	const write_plan unbuilt{};
	check(!unbuilt.write_pages_except(pages, image, written, write));
	check(!unbuilt.write_page_except_ranges(pages[0], image.data(), skipped, write));
	check(memory == std::vector<std::uint8_t>(8192, 0x55));
	image.pop_back();
	check(!restore.write_pages_except(pages, image, written, write));
}

PBD_TEST(PbdCheckpointMemory, AFailedSecondGuestWriteLeavesTheFirstPageRestored)
{
	const std::vector<std::uint32_t> pages{0x1000, 0x3000};
	std::vector<std::uint8_t> image(8192, 0x11), memory(8192, 0x77);
	pbd::checkpoint_memory::write_plan restore;
	restore.build(pages);
	std::uint64_t written = 0;
	std::uint32_t calls = 0;
	const bool complete = restore.write_pages_except(pages, image, written,
		[&](std::uint32_t address, std::span<const std::uint8_t> bytes)
		{
			++calls;
			if (address == pages[1])
				return false;
			std::copy(bytes.begin(), bytes.end(), memory.begin());
			return true;
		});
	check(!complete && calls == 2 && written == 4096);
	check(memory[0] == 0x11 && memory[4095] == 0x11);
	check(memory[4096] == 0x77 && memory.back() == 0x77);
}

PBD_TEST(PbdUndoRestore, AFullJournalOnlyOverflowsOnANewPage)
{
	pbd::replay_checkpoint::page_journal journal;
	journal.prepare();
	const auto reserved = journal.storage_bytes();
	std::array<std::uint8_t, 4096> page{};
	constexpr std::uint32_t last = 0xfffff000;
	for (std::uint32_t i = 0; i < 4096; ++i)
	{
		page.front() = static_cast<std::uint8_t>(i);
		check(journal.capture(last - i * 4096, page.data()));
	}
	page.front() = 17;
	check(!journal.capture(last, page.data()));
	check(!journal.overflow && journal.bytes.front() == 0);
	check(!journal.capture(0, page.data()));
	check(journal.overflow && journal.pages.size() == 4096);
	check(journal.bytes.size() == 4096 * page.size() && journal.storage_bytes() == reserved);

	journal.clear();
	check(!journal.overflow && journal.capture(last, page.data()));
	check(journal.bytes.front() == 17 && journal.storage_bytes() == reserved);
}

PBD_TEST(PbdUndoRestore, ReturningToASealedJournalKeepsTheFirstCopy)
{
	pbd::replay_checkpoint::page_journal journal;
	std::array<std::uint8_t, 4096> page{};
	page.back() = 13;
	journal.prepare();
	check(journal.capture(4096, page.data()));
	journal.seal();
	journal.prepare();
	const auto reserved = journal.storage_bytes();
	page.back() = 29;
	check(!journal.capture(4096, page.data()));
	check(journal.capture(0, page.data()));
	check(journal.pages.size() == 2 && journal.pages[0] == 4096 && journal.pages[1] == 0);
	check(journal.bytes[4095] == 13 && journal.bytes.back() == 29);
	check(journal.storage_bytes() == reserved && !journal.overflow);
}

namespace
{
	struct restore_host
	{
		std::string calls;
		char failure;
		bool step(char name)
		{
			calls += name;
			return name != failure;
		}
		bool lock_sound()
		{
			return step('L');
		}
		bool sound_history_ok()
		{
			return step('H');
		}
		void unlock_sound()
		{
			step('U');
		}
		void rewind(auto write)
		{
			step('[');
			write();
			step(']');
		}
		bool count_picture()
		{
			return step('+');
		}
		void cancel_picture()
		{
			step('-');
		}
		bool undo()
		{
			return step('J');
		}
		bool write_pages()
		{
			return step('W');
		}
		bool read_pages()
		{
			return step('R');
		}
		void write_owner()
		{
			step('O');
		}
	};
} // namespace

PBD_TEST(PbdUndoRestore, CheckpointFailureKeepsTheSameWriteAndReleaseOrder)
{
	using namespace pbd::checkpoint;
	const auto run = [](char failure, options policy, std::string_view expected, bool success)
	{
		restore_host host{{}, failure};
		result out;
		check(apply(host, policy, out) == success);
		pbd::test::check_bytes(host.calls, expected);
		check(out.voice_refused == (failure == 'L'));
		check(out.voice_history_refused == (failure == 'H'));
		check(out.started == (expected.find('J') != expected.npos));
		check(out.undo_ok == (expected.find('W') != expected.npos));
		check(out.write_ok == (expected.find('O') != expected.npos));
		check(out.restore_counted == (expected.find('+') != expected.npos && failure != '+'));
	};
	constexpr options strict{true, true, true};
	run('L', strict, "L", false);
	run('H', strict, "LHU", false);
	run('J', strict, "LH[+J]-U", false);
	run('W', strict, "LH[+JW]-U", false);
	run('+', strict, "LH[+JW]ROU", true);
	run('R', strict, "LH[+JW]ROU", false);
	run('R', {true, false, false}, "LH[JW]ROU", true);
	run(' ', {}, "LH[JW]OU", true);
	run(' ', strict, "LH[+JW]ROU", true);
}
