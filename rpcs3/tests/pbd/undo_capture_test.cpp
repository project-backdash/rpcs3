#include "local_fight_fixture.h"
#include "failing_allocations.h"
#include "pbd_test_directory.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/rollback/pbd_correction_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_row_records.h"
#include "Emu/PBD/emulator/rollback/pbd_undo_capture.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <future>
#include <thread>
#include <vector>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::local_fight_fixture;
using pbd::test::temporary_directory;

PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, WindowRecordsUseTheCountersTakenAtTheBoundary)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	auto& peer = call.match.peer;
	peer.prediction.corrections = 4;
	peer.link.dropped_foreign = 7;
	peer.link.endpoint_changes = 2;
	update_sample row{};
	const tick_call tick{call.engine, call.match, *session.owner, 32, row};
	const auto counts = tick.counters();
	peer.prediction.corrections++;
	const auto record = completed_window(call.engine.correction, call.engine.pacing, counts, true, 100);
	check(record.boundary == 32 && record.cid == 4 && record.foreign == 7 && record.endpoint_changes == 2);
	check(record.wall_ns == 100 && record.replay_vblank);
}

PBD_TEST(PbdUndoCapture, OnlyStartedHelpersShareTheCheckpoint)
{
	constexpr u32 base = 0x10080000;
	const pbd::test::guest_memory memory{base};
	std::vector<u32> pages;
	for (u32 i = 0; i < 8; ++i)
	{
		pages.push_back(base + i * 8192);
		vm::write8(pages.back(), static_cast<u8>(i + 1));
	}
	checkpoint_pages serial;
	serial.start(pages, 0);
	std::vector<u8> expected(serial.bytes());
	check(serial.copy(expected.data()));
	for (const u32 fail_at : {1u, 2u, 3u})
	{
		checkpoint_pages parallel;
		u32 launches = 0;
		parallel.start(pages, 3, [&](auto work)
			{
				if (++launches == fail_at)
					throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
				return std::thread(work);
			});
		check(parallel.shares() == fail_at);
		std::vector<u8> actual(serial.bytes(), 0xff);
		check(parallel.copy(actual.data()) && actual == expected);
	}
}

PBD_TEST(PbdUndoCapture, CheckpointReadsKeepGuestBytesAndRespectTheMappingEnd)
{
	constexpr u32 base = 0x10080000, end = base + 0x10000;
	const pbd::test::guest_memory memory{base};
	std::array<u8, 128> bytes{};
	for (u32 i = 0; i < bytes.size(); ++i)
	{
		bytes[i] = static_cast<u8>(i + 1);
		vm::write8(end - 128 + i, bytes[i]);
	}
	alignas(16) std::array<u8, 129> copy{};
	check(vm::try_read_stream(end - 128, copy.data(), 128));
	check(std::equal(bytes.begin(), bytes.end(), copy.begin()) && copy.back() == 0);
	copy.fill(0);
	check(vm::try_read_stream(end - 128, copy.data() + 1, 128));
	check(copy.front() == 0 && std::equal(bytes.begin(), bytes.end(), copy.begin() + 1));
	check(!vm::try_read_stream(end - 64, copy.data(), 128));

	std::array<be_t<u16>, 2> fields{};
	check(pbd::guest_memory::read_array(end - 4, fields));
	check(fields[0] == 0x7d7e && fields[1] == 0x7f80);
	check(!pbd::guest_memory::read_array(end - 2, fields));
}

PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, ReplayTakeoverRefusesLargeHostPagesBeforeArming)
{
	local_fight_fixture session;
	check(!session.engine().correction.enabled && session.playback().replay.takeover_fast);
	const bool previous = g_pbd_tick_undo_enabled.exchange(false);
	for (const long bytes : {16384L, 65536L})
	{
		bool refused = false;
		try
		{
			session.prepare_undo_capture(bytes);
		}
		catch (const session_error& error)
		{
			refused = error.message && std::string_view(error.message) == "undo_host_page_size";
		}
		check(refused && !g_pbd_tick_undo_enabled.load() && !session.engine().writes.armed());
	}
	g_pbd_tick_undo_enabled.store(previous);
}

PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, ArmingAReplayDoesNotNeedAnotherPageList)
{
	local_fight_fixture session;
	auto& writes = session.engine().writes;
	const auto undo_enabled = g_pbd_tick_undo_enabled.load();
	session.prepare_undo_capture();
	tick_sample tick{};
	bool armed = false;
	{
		pbd::test::failing_allocations failure(1u << 18);
		writes.begin_tick(0, nullptr, true, tick);
		armed = writes.armed() && writes.counts().armed_pages;
		writes.release();
	}
	g_pbd_tick_undo_enabled.store(undo_enabled);
	check(armed && !writes.armed());
}

PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, AReplayAcceptsWritesWhileTheFirstPagesAreBeingArmed)
{
	local_fight_fixture session;
	auto& engine = session.engine();
	check(engine.checkpoint.ring.empty() && session.playback().replay.takeover_fast);
	check(!session.playback().takeover.fault_armed);
	std::vector<u32> pages{0x10081000 >> 12};
	const auto undo_enabled = g_pbd_tick_undo_enabled.load();
	session.prepare_undo_capture();
	const auto active = g_pbd_fault_capture_active.exchange(true);
	engine.writes.change_protection(pages, true);
	// Another thread can write as soon as the first page is protected.
	const bool handled = session.runtime.tick_write_fault(pages.front());
	engine.writes.change_protection(pages, false);
	g_pbd_fault_capture_active.store(active);
	g_pbd_tick_undo_enabled.store(undo_enabled);
	check(handled && engine.writes.counts().events == 1, "the first replay write escaped capture");
}

PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, ADelayedRemapCannotProtectAPageAfterDisarm)
{
	local_fight_fixture session;
	auto& engine = session.engine();
	constexpr u32 address = 0x10081000, page = address >> 12;
	const auto protected_page = []
	{
		return pbd_fault_page_armed(page);
	};
	check(!g_pbd_fault_capture_active.load() && !protected_page());
	const auto undo_enabled = g_pbd_tick_undo_enabled.load();
	session.prepare_undo_capture();
	engine.writes.m_armed = true;
	g_pbd_fault_capture_active.store(true);
	session.runtime.tick_pages_remapped(address, 4096, true);
	const bool armed = protected_page();
	// A second notice passes the session check but waits for the boundary to release the capture lock.
	engine.writes.release();
	const bool released = !protected_page();
	engine.writes.remapped(address, 4096, true);
	const bool rearmed = protected_page();
	engine.writes.release_all();
	g_pbd_tick_undo_enabled.store(undo_enabled);
	check(armed && released);
	check(!rearmed && engine.writes.counts().remaps == 1,
		"a late remap protected a page after capture stopped");
}

// Another thread reports a mapping change with the memory lock held, so the note may not allocate, however many come.
PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, AMappingChangeIsNotedWithoutAllocating)
{
	local_fight_fixture session;
	auto& engine = session.engine();
	constexpr u32 address = 0x10081000, page = address >> 12;
	const auto undo_enabled = g_pbd_tick_undo_enabled.load();
	session.prepare_undo_capture();
	auto& writes = engine.writes;
	writes.m_armed = true;
	writes.m_tick = 41;
	// The middle page is one that capture never protects.
	writes.m_never_armed.add(page + 1);
	g_pbd_fault_capture_active.store(true);
	writes.remapped(address, 3 * 4096, true);
	const bool around = pbd_fault_page_armed(page) && !pbd_fault_page_armed(page + 1) && pbd_fault_page_armed(page + 2);
	writes.remapped(address, 3 * 4096, false);
	const bool lifted = !pbd_fault_page_armed(page) && !pbd_fault_page_armed(page + 2);
	const auto* const storage = writes.m_added.remaps.data();
	for (usz i = 0; i < write_capture::max_remaps; ++i)
		writes.remapped(address, 4096, false);
	writes.release();
	g_pbd_tick_undo_enabled.store(undo_enabled);

	check(around && lifted, "a mapping change protected the wrong pages");
	const auto& notes = writes.m_added.remaps;
	check(notes.size() == write_capture::max_remaps && notes.data() == storage, "a mapping change grew the notes");
	check(writes.counts().remaps == notes.size() + 2);
	check(notes[0].tick == 41 && notes[0].address == address && notes[0].size == 3 * 4096 && notes[0].armed == 2 && notes[0].writable);
	check(notes[1].armed == 0 && !notes[1].writable);
	const auto counts = writes.counts();
	check(counts.remapped_since(41) && counts.remapped_since(33) && !counts.remapped_since(42),
		"a correction must know whether it goes back across the change");
}

PBD_TEST(PbdUndoCapture, EveryProtectedPageBelongsToCaptureUntilItIsWritable)
{
	std::atomic<u64> words[2]{1, 4};
	const auto armed = [&]
	{
		return words[0].load() == (u64{3} << 62 | 1) && words[1].load() == 7;
	};
	bool visible_on_arm = false, visible_on_release = false;
	write_capture::protect_run(words, 62, 65, true, [&]
		{
			visible_on_arm = armed();
		});
	check(armed());
	write_capture::protect_run(words, 62, 65, false, [&]
		{
			visible_on_release = armed();
		});
	check(words[0].load() == 1 && words[1].load() == 4);
	check(visible_on_arm, "a writer can reach a protected page before capture claims it");
	check(visible_on_release, "a writer can still fault on a page after capture drops it");

	std::atomic<u64> span[3]{};
	write_capture::protect_run(span, 63, 128, true, [] {});
	check(span[0].load() == (u64{1} << 63) && span[1].load() == ~u64{0} && span[2].load() == 1);
	write_capture::protect_run(span, 91, 91, false, [] {});
	check(span[1].load() == ~(u64{1} << 27));
	write_capture::protect_run(span, 63, 128, false, [] {});
	check(!span[0].load() && !span[1].load() && !span[2].load());
}

PBD_TEST(PbdUndoCapture, OverflowStillRearmsEveryPageWithoutGrowingTheList)
{
	released_pages released;
	released.prepare();
	const auto capacity = released.in_order().capacity();
	constexpr u32 first = 0x10000;
	constexpr u32 count = 8192;
	// A remap can arm the same page again before the tick ends.
	for (u32 i = count; i > 0; --i)
	{
		released.add(first + i - 1);
		released.add(first);
	}
	auto& pages = released.in_order();
	check(pages.size() == count);
	for (u32 i = 0; i < count; ++i)
		check(pages[i] == first + i);
	check(pages.capacity() == capacity, "a write grew the list inside the fault handler");
	pages.clear();
	released.add(first);
	check(released.in_order() == std::vector<u32>{first});
}

PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, NoWriterCanEnterANewJournalBeforeItsPagesAreArmed)
{
	static_assert(!std::is_copy_constructible_v<capture_guard>);
	replay_pacing::channel pacing;
	auto engine = std::make_unique<rollback_engine>(pacing, configuration::current());
	auto& writes = engine->writes;
	ring_entry entry;
	entry.foreign_pages.push_back(0x10081000);
	entry.undo_overflow = true;
	bool interrupted = false;
	writes.change_tick(3, &entry, [&]
		{
			check(writes.m_tick == 3 && !entry.undo_overflow && entry.foreign_pages.empty());
			// A writer tries the capture lock once while the new tick still has the old page protections.
			std::thread writer([&]
				{
					bool expected = false;
					interrupted = writes.m_lock.compare_exchange_strong(expected, true);
					if (interrupted)
						writes.m_lock.store(false);
				});
			writer.join();
		});
	check(!interrupted, "a writer entered between journal reset and rearm");
	check(!writes.m_lock.load());
}

// A tick in which another thread writes a page first and the owner writes the same page afterwards.
PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, APageAnotherThreadWroteFirstIsCountedAndNotUndone)
{
	for (const bool capture_foreign : {false, true})
	{
		local_fight_fixture session;
		auto call = session.make_boundary();
		auto& engine = call.engine;
		constexpr u32 owned = 0x10081000, shared = 0x10082000;
		engine.checkpoint.ring.resize(2);
		const auto undo_enabled = g_pbd_tick_undo_enabled.load();
		session.prepare_undo_capture();
		engine.writes.rules.capture_foreign = capture_foreign;
		engine.writes.start_match();
		vm::write8(owned, 17);
		vm::write8(shared, 17);

		auto& entry = engine.checkpoint.ring[3 % engine.checkpoint.ring.size()];
		entry.valid = true;
		entry.index = 3;
		const auto active = g_pbd_fault_capture_active.exchange(true);
		// Only the shared page is armed: a real store of this test must not fault.
		std::vector<u32> pages{shared >> 12};
		engine.writes.change_tick(3, &entry, [&]
			{
				engine.writes.m_armed = true;
				engine.writes.change_protection(pages, true);
			});
		undo_capture capture{engine.writes, engine.checkpoint.ring, call.playback};
		engine.writes.save_page(entry, session.owner.get(), owned);
		vm::write8(owned, 23);
		const bool handled = session.runtime.tick_write_fault(shared >> 12);
		const bool released = !pbd_fault_page_armed(shared >> 12);
		engine.writes.change_protection(pages, false);
		g_pbd_fault_capture_active.store(active);
		g_pbd_tick_undo_enabled.store(undo_enabled);
		check(handled && released);
		vm::write8(shared, 23);
		capture.store(shared, 1);
		vm::write8(shared, 29);

		const auto counts = engine.writes.counts();
		const auto writers = engine.writes.finish_match();
		check(counts.foreign == 1 && counts.foreign_pages == 1);
		check(writers.count == 1 && writers.writers == 1 && writers.first[0].page == shared);
		check(entry.foreign_pages == std::vector<u32>{shared});
		check(entry.undo_pages.size() == (capture_foreign ? 2u : 1u) && entry.undo_pages.front() == owned);

		const u32 index = 4;
		engine.correction.window.aim(index, 1, false);
		check(apply_undo(engine.correction.undo, engine.checkpoint.memory, engine.checkpoint.ring, engine.correction.window.first(), index));
		check(vm::read8(owned) == 17);
		// Undoing the shared page would take the other thread's bytes back too, so it keeps the owner's last store.
		check(vm::read8(shared) == (capture_foreign ? 17 : 29));
		check(engine.correction.undo.foreign.size() == 1 && engine.correction.undo.foreign[0] == std::array<u32, 2>{shared, 3});
	}
}

// A page another thread writes first in one tick, then the owner in the next. The other thread's second write no
// longer faults, so the undo takes it back with the page, and only the count tells of it.
PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, AnOwnersFirstWriteToASharedPageIsCounted)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	auto& engine = call.engine;
	constexpr u32 shared = 0x10082000, p = shared >> 12;
	engine.checkpoint.ring.resize(2);
	const auto undo_enabled = g_pbd_tick_undo_enabled.load();
	session.prepare_undo_capture();
	vm::write8(shared, 17);
	vm::write8(shared + 1, 17);
	const auto active = g_pbd_fault_capture_active.exchange(true);
	undo_capture capture{engine.writes, engine.checkpoint.ring, call.playback};
	const auto write_first = [&](u32 tick, cpu_thread* cpu)
	{
		auto& entry = engine.checkpoint.ring[tick % engine.checkpoint.ring.size()];
		entry.valid = true;
		entry.index = tick;
		std::vector<u32> pages{p};
		engine.writes.change_tick(tick, &entry, [&]
			{
				engine.writes.change_protection(pages, true);
			});
		capture.write_fault(p, cpu);
		return !pbd_fault_page_armed(p);
	};
	const bool foreign_first = write_first(3, nullptr);
	const auto before = engine.writes.counts().shared;
	const bool owner_first = write_first(4, session.owner.get());
	g_pbd_fault_capture_active.store(active);
	g_pbd_tick_undo_enabled.store(undo_enabled);
	vm::write8(shared, 23);
	vm::write8(shared + 1, 29);

	const auto counts = engine.writes.counts();
	check(foreign_first && owner_first && !before);
	check(counts.shared == 1 && counts.foreign == 1 && counts.saves == 1);
	const u32 index = 5;
	engine.correction.window.aim(index, 1, false);
	check(apply_undo(engine.correction.undo, engine.checkpoint.memory, engine.checkpoint.ring, engine.correction.window.first(), index));
	check(vm::read8(shared) == 17 && vm::read8(shared + 1) == 17);
	check(engine.correction.undo.foreign.empty());
}

PBD_TEST_IN(local_fight_fixture, PbdUndoCapture, HostTimingWaitsForTheCompleteFault)
{
	const temporary_directory directory;
	replay_pacing::channel pacing;
	auto engine = std::make_unique<rollback_engine>(pacing, configuration::current());
	auto match = std::make_unique<peer_match>();
	check(engine->correction.file.open(env::to_utf8(directory.path / "host-timing.jsonl")));
	engine->correction.file.start();
	engine->host_timing.enabled = true;
	write_host_timing(engine->host_timing, engine->correction, engine->writes, engine->next_index, match->peer.prediction, false);

	// A writer still owns the counters until it has added both the fault and the time it took.
	std::promise<void> reading;
	std::future<void> reader;
	bool interrupted = false;
	{
		const capture_guard writer{engine->writes.m_lock};
		reader = std::async(std::launch::async, [&]
			{
				reading.set_value();
				write_host_timing(engine->host_timing, engine->correction, engine->writes, engine->next_index, match->peer.prediction, false);
			});
		reading.get_future().wait();
		interrupted = reader.wait_for(std::chrono::milliseconds(100)) == std::future_status::ready;
	}
	reader.get();
	engine->correction.file.close();
	check(engine->host_timing.stretch.pending());
	check(!interrupted, "host timing read counters while a writer still owned them");
}

PBD_TEST(PbdUndoCapture, RewindKeepsTheFirstWriteWithoutGrowingTheJournal)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	auto& engine = call.engine;
	auto& playback = call.playback;
	playback.rewind.enabled = true;
	call.replays().rewind_capture(30);
	check(playback.rewind.points.size() == 1);
	const auto& anchor = playback.rewind.points.back()->anchor;
	const auto reserved = anchor.journal.storage_bytes();
	constexpr u32 page = 0x10081000;
	undo_capture capture{engine.writes, engine.checkpoint.ring, playback};
	vm::write8(page, 17);
	capture.capture_rewind_page(false, page);
	check(anchor.journal.pages.empty());
	capture.capture_rewind_page(true, page);
	vm::write8(page, 18);
	capture.capture_rewind_page(true, page);
	check(!anchor.journal.overflow && anchor.journal.pages.size() == 1);
	check(anchor.journal.pages.front() == page);
	check(anchor.journal.bytes.size() == 4096 && anchor.journal.bytes.front() == 17);
	check(anchor.journal.storage_bytes() == reserved,
		"the first write grew the rewind journal inside the fault handler");
}

PBD_TEST(PbdUndoCapture, ReturningToABookmarkReservesTheDecodedJournalBeforeTheNextWrite)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	auto& engine = call.engine;
	auto& playback = call.playback;
	auto& rewind = playback.rewind;
	rewind.enabled = true;
	rewind.budget = 128ull << 20;
	call.replays().rewind_capture(30);
	check(rewind.points.size() == 1);
	constexpr u32 first = 0x10081000, second = 0x10082000;
	undo_capture capture{engine.writes, engine.checkpoint.ring, playback};
	vm::write8(first, 11);
	capture.capture_rewind_page(true, first);
	vm::write8(first, 22);
	call.replays().rewind_capture(60);
	check(rewind.points.size() == 2 && rewind.points.front()->sealed);
	// Returning to a bookmark between the two checkpoints makes the older journal writable again.
	call.replays().rewind_forget_after(45);
	check(rewind.points.size() == 1 && !rewind.points.front()->sealed);
	const auto& anchor = rewind.points.front()->anchor;
	check(!anchor.journal.overflow && anchor.index == 30);
	const auto reserved = anchor.journal.storage_bytes();
	capture.capture_rewind_page(true, first);
	vm::write8(second, 33);
	capture.capture_rewind_page(true, second);
	check(!anchor.journal.overflow && anchor.journal.pages.size() == 2);
	check(anchor.journal.pages[0] == first && anchor.journal.pages[1] == second);
	check(anchor.journal.bytes.size() == 8192);
	check(anchor.journal.bytes[0] == 11 && anchor.journal.bytes[4096] == 33);
	check(anchor.journal.storage_bytes() == reserved,
		"the resumed journal grew inside the fault handler");
}

namespace
{
	// Guest memory for `bytes` of journal, told apart by its first and last byte.
	void map_journal_pages(u32 base, u32 bytes)
	{
		check(vm::map(base, bytes, vm::block_size_64k));
		check(vm::falloc(base, bytes));
		vm::write8(base, 17);
		vm::write8(base + bytes - 1, 29);
	}
} // namespace

PBD_TEST(PbdUndoCapture, AFullTakeoverJournalKeepsItsFirstCopiesWithinTheReservedStorage)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	auto& engine = call.engine;
	auto& playback = call.playback;
	constexpr u32 base = 0x11000000, pages = 4096, bytes = pages * 4096;
	map_journal_pages(base, bytes);
	call.replays().request_takeover_capture(30);
	check(call.replays().capture_takeover(30));
	const auto& anchor = playback.takeover.keyframe;
	const auto reserved = anchor.journal.storage_bytes();
	undo_capture capture{engine.writes, engine.checkpoint.ring, playback};
	capture.capture_takeover_page(false, base);
	check(anchor.journal.pages.empty());
	u32 saved = 0;
	for (u32 page = base; page < base + bytes; page += 4096)
		saved += capture.capture_takeover_page(true, page);
	vm::write8(base, 23);
	check(saved == pages && !capture.capture_takeover_page(true, base), "a second write replaced or counted a saved page");
	check(!anchor.journal.overflow && anchor.journal.pages.size() == pages);
	check(anchor.journal.bytes.size() == bytes);
	check(anchor.journal.bytes.front() == 17 && anchor.journal.bytes.back() == 29);
	// A first write to one more page must refuse the restore without replacing any saved page.
	check(!capture.capture_takeover_page(true, 0x10081000));
	check(anchor.journal.overflow && anchor.journal.pages.size() == pages);
	check(anchor.journal.bytes.size() == bytes);
	check(anchor.journal.storage_bytes() == reserved, "the page index grew during takeover capture");
}

PBD_TEST(PbdUndoCapture, EvictionKeepsTheEarliestCopyAcrossTwoJournals)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	auto& engine = call.engine;
	auto& playback = call.playback;
	undo_capture capture{engine.writes, engine.checkpoint.ring, playback};
	auto& rewind = playback.rewind;
	rewind.enabled = true;
	rewind.budget = 128ull << 20;
	constexpr u32 base = 0x11000000, pages = 4096, bytes = pages * 4096, extra = 0x10081000;
	map_journal_pages(base, bytes);
	vm::write8(extra, 33);
	call.replays().rewind_capture(30);
	check(rewind.points.size() == 1);
	for (u32 page = base; page < base + bytes; page += 4096)
		capture.capture_rewind_page(true, page);
	vm::write8(base, 23);
	call.replays().rewind_capture(60);
	check(rewind.points.size() == 2);
	capture.capture_rewind_page(true, base);
	capture.capture_rewind_page(true, extra);
	vm::write8(base, 41);
	vm::write8(extra, 43);
	call.replays().rewind_capture(90);
	check(rewind.points.size() == 3);
	for (const auto& point : rewind.points)
		if (point->sealed)
			point->sealed->wait();

	// The middle checkpoint adds a page to a full journal but cannot replace an earlier copy.
	rewind.budget = 1;
	rewind.bytes = call.replays().trim_rewind_points(rewind.bytes);
	check(rewind.points.size() == 2 && rewind.points.back()->anchor.index == 90);
	const auto& first = rewind.points.front()->anchor;
	check(first.index == 30 && !first.journal.overflow && first.journal.pages.size() == pages + 1);
	check(first.journal.pages.front() == base && first.journal.pages.back() == extra);
	check(first.journal.bytes.size() == bytes + 4096);
	check(first.journal.bytes.front() == 17 && first.journal.bytes[bytes - 1] == 29);
	check(first.journal.bytes[bytes] == 33);
}
