#include "pbd_test.h"

#include "Emu/PBD/emulator/rollback/pbd_owner_flags.h"
#include "Emu/PBD/emulator/session/pbd_freeze_readers.h"
#include "Emu/PBD/core/session/pbd_requested_snapshot.h"

#include "Emu/Cell/SPUBlock.h"
#include "Emu/hle_locks.hpp"
#include "Utilities/File.h"
#include "Utilities/Thread.h"
#include "Emu/savestate_utils.hpp"
#include "Emu/system_config.h"

#include <array>

namespace
{
	constexpr std::array deferred{
		cpu_flag::suspend, cpu_flag::pause, cpu_flag::memory, cpu_flag::signal,
		cpu_flag::notify, cpu_flag::yield, cpu_flag::preempt};
	constexpr auto empty = cpu_flag::stop - cpu_flag::stop;
	static_assert(pbd::owner_flags_allowed(empty, false, false));
	static_assert(pbd::owner_flags_allowed(cpu_flag::pause, true, false));
	static_assert(pbd::owner_flags_allowed(cpu_flag::suspend, true, true));
	static_assert(!pbd::owner_flags_allowed(cpu_flag::suspend, true, false));
	static_assert(!pbd::owner_flags_allowed(cpu_flag::notify, false, true));
	static_assert(!pbd::owner_flags_allowed(cpu_flag::wait + cpu_flag::notify, true, true));
} // namespace

PBD_TEST(PbdOwnerFlags, OutsideItsScopeNoFlagIsAllowed)
{
	for (const bool preemption : {false, true})
	{
		pbd::test::check(pbd::owner_flags_allowed(empty, false, preemption), "zero flags need no admission");
		for (u32 bit = 0; bit < 32; ++bit)
		{
			pbd::test::check(!pbd::owner_flags_allowed(static_cast<cpu_flag>(bit), false, preemption),
				"every nonzero flag, including unknown bits, refuses outside admission");
		}
	}
}

PBD_TEST(PbdOwnerFlags, ASuspendedOwnerNeedsAnAcknowledgedPreemption)
{
	for (u32 subset = 0; subset < (1u << deferred.size()); ++subset)
	{
		auto flags = empty;
		for (u32 bit = 0; bit < deferred.size(); ++bit)
			if (subset & (1u << bit))
				flags += deferred[bit];
		for (const bool preemption : {false, true})
		{
			const bool expected = !(flags & cpu_flag::suspend) || preemption;
			pbd::test::check(pbd::owner_flags_allowed(flags, true, preemption) == expected,
				"each deferred combination passes only with acknowledged scheduler suspension");
		}
	}
}

PBD_TEST(PbdOwnerFlags, AnUnlistedFlagIsRefusedBesideAnyOther)
{
	auto allowed = empty;
	for (const auto flag : deferred)
		allowed += flag;
	for (u32 bit = 0; bit < 32; ++bit)
	{
		const auto flag = static_cast<cpu_flag>(bit);
		if (allowed & flag)
			continue;
		for (const bool preemption : {false, true})
		{
			pbd::test::check(!pbd::owner_flags_allowed(flag, true, preemption),
				"unlisted flags and unknown bits refuse even inside admission");
			pbd::test::check(!pbd::owner_flags_allowed(allowed + flag, true, preemption),
				"scheduler flags cannot hide an unlisted flag");
		}
	}
}

// Scheduler work may arrive before servicing, between servicing and admission, or inside the owner guard.
// Service it on entry and defer it after servicing so host timing cannot refuse the same boundary on one peer.
PBD_TEST(PbdOwnerFlags, HostTimedWorkNeverRefusesARequest)
{
	for (u32 subset = 0; subset < (1u << deferred.size()); ++subset)
	{
		auto flags = empty;
		for (u32 bit = 0; bit < deferred.size(); ++bit)
			if (subset & (1u << bit))
				flags += deferred[bit];
		for (const bool preemption : {false, true})
		{
			// A suspension LV2 did not raise for preemption is not scheduler work: refused wherever it is seen.
			if (flags & cpu_flag::suspend && !preemption)
			{
				pbd::test::check(pbd::owner_service_entry(flags, preemption) == pbd::owner_entry::refuse_suspension);
				pbd::test::check(!pbd::owner_flags_allowed(flags, true, preemption));
				continue;
			}
			const auto entry = pbd::owner_service_entry(flags, preemption);
			pbd::test::check(entry == (flags ? pbd::owner_entry::service : pbd::owner_entry::ready),
				"host-timed work on entry is serviced, never refused (pause from suspend_all included)");
			pbd::test::check(pbd::owner_flags_allowed(flags, true, preemption),
				"the same work raised after servicing is accepted as the owner_guard opened next defers it");
		}
	}
	// The thread's own wait flag is serviced on entry too.
	pbd::test::check(pbd::owner_service_entry(cpu_flag::wait + cpu_flag::suspend, true) == pbd::owner_entry::service);
}

PBD_TEST(PbdOwnerFlags, StopDebugAndDiagnosticRequestsRefuseOnEntry)
{
	auto serviced = cpu_flag::wait + cpu_flag::pause + cpu_flag::suspend;
	for (const auto flag : deferred)
		serviced += flag;
	for (u32 bit = 0; bit < 32; ++bit)
	{
		const auto flag = static_cast<cpu_flag>(bit);
		if (serviced & flag)
			continue;
		for (const bool preemption : {false, true})
		{
			pbd::test::check(pbd::owner_service_entry(flag, preemption) == pbd::owner_entry::refuse_flags,
				"stop, exit, debugger, temp, pending and unknown bits are never serviced for a request");
			pbd::test::check(pbd::owner_service_entry(serviced + flag, preemption) == pbd::owner_entry::refuse_flags,
				"scheduler work cannot hide a stop or debugger request");
		}
	}
}

PBD_TEST(PbdOwnerFlags, AWorkerWithoutACpuCanOnlyPublishToAnEmptyList)
{
	cpu_thread::suspend_work owner{}, worker{}, cpu{};
	atomic_t<cpu_thread::suspend_work*> head{&owner};
	int waits = 0;
	const bool pushed = worker.publish(head, false, [&]
		{
			// On the first pass the owner has published but has yet to take the lock.
			if (++waits == 2)
				head.store(nullptr);
		});
	pbd::test::check(pushed && waits == 2 && !worker.next && head.load() == &worker, "worker must be first");
	pbd::test::check(cpu.publish(head, true, [] {}) && cpu.next == &worker, "a CPU can join a pending suspension");
	head.store(nullptr);
	worker.cancel_if_not_suspended = true;
	pbd::test::check(!worker.publish(head, false, [] {}) && !head.load(), "conditional work needs a suspension");
}

PBD_TEST(PbdOwnerFlags, AFailedDispatcherStillWakesDuplicateBlockCompilers)
{
	struct entry
	{
		struct slot
		{
			int value = 0;
			int notified = 0;
			void operator=(int fn)
			{
				value = fn;
			}
			void notify_all()
			{
				notified = value;
			}
		} compiled;
	};

	for (bool ready : {false, true})
	{
		entry block{};
		const bool installed = spu_block::install(block, 17, [&]
			{
				pbd::test::check(block.compiled.value == 17, "dispatcher needs the published entry");
				return ready;
			});
		pbd::test::check(installed == ready && block.compiled.notified == 17, "notify on both allocation paths");
	}
}

PBD_TEST(PbdOwnerFlags, ABlockWithAllRegistersStoredIsSavableAtPauseAcknowledgement)
{
	struct thread
	{
		bool unsavable = true;
		bool at_pause = false;
		bool escape = false;
		bool check_state()
		{
			at_pause = unsavable;
			return escape;
		}
	};

	for (bool stored : {false, true})
	{
		for (bool escape : {false, true})
		{
			thread spu{true, false, escape};
			pbd::test::check(spu_block::check_state(spu, stored) == escape, "keep the escape decision");
			pbd::test::check(spu.at_pause == !stored && spu.unsavable == !stored, "only a complete spill permits saving");
		}
	}
}

PBD_TEST(PbdOwnerFlags, ARefusalKeepsTheRegistersFromTheSuspension)
{
	struct context
	{
		unsigned id;
		unsigned pc;
		bool unsavable;
		const char* current_func;
	} spu{17, 24, true, "wait"};

	const auto snapshot = spu_block::save_status::capture(spu);
	spu = {18, 48, false, nullptr};
	pbd::test::check(snapshot.id == 17 && snapshot.pc == 24 && snapshot.unsavable && snapshot.in_function,
		"a resumed thread cannot change the reported blocker");
}

PBD_TEST(PbdOwnerFlags, SaveLimitsUseTheBootDirectoryBeforeRestart)
{
	static_assert(decltype(g_cfg.savestate.max_files)::min == 1);
	for (const std::string title : {"", "TEST00001"})
	{
		for (bool suspend : {false, true})
		{
			const std::string original = "games/demo.elf";
			std::string boot = original;
			const auto folder = get_savestate_file(title, original, -1);
			const auto saved = folder + "demo_1_1.SAVESTAT.zst";
			std::string cleaned;
			finish_savestate(boot, saved, suspend, true, [&](const auto& path)
				{
					cleaned = get_savestate_file(title, path, -1);
				});
			pbd::test::check(cleaned == folder);
			pbd::test::check(boot == (suspend ? original : saved));
			finish_savestate(boot, saved, suspend, false, [](const auto&) { pbd::test::check(false); });
		}
	}
}

PBD_TEST(PbdOwnerFlags, UnnamedNestedLocksCannotRemoveAnOuterName)
{
	hle_locks_t::call_names calls;
	const auto fail = []() -> std::string { throw std::bad_alloc{}; };
	calls.push(fail);
	calls.pop();
	pbd::test::check(calls.threads.empty());
	calls.push([] { return std::string("outer"); });
	calls.push(fail);
	calls.push([] { return std::string("inner"); });
	calls.pop();
	calls.pop();
	pbd::test::check(calls.threads.at(std::this_thread::get_id()).names == std::vector<std::string>{"outer"});
	calls.pop();
	pbd::test::check(calls.threads.empty());
}

PBD_TEST(PbdOwnerFlags, CpuBreakdownOnlyUsesConsecutiveSamples)
{
	atomic_t<u64> ppu{1}, rsx{1};
	pbd::test::check(thread_ctrl::cycle_delta(ppu, 91) == 90);
	pbd::test::check(thread_ctrl::cycle_delta(ppu, 91) == 0);
	pbd::test::check(thread_ctrl::cycle_delta(rsx, 11) == 10);
	pbd::test::check(thread_ctrl::cycle_delta(rsx, 0) == 0);
	pbd::test::check(thread_ctrl::cycle_delta(rsx, 101) == 0);
	pbd::test::check(thread_ctrl::cycle_delta(rsx, 106) == 5);
}

PBD_TEST(PbdOwnerFlags, ADecoderOpenedBetweenSaveChecksWakesTheWaitingCall)
{
	struct counter
	{
		s64 value = 0;
		bool waiting = false;

		bool compare_and_swap_test(s64 expected, s64 next)
		{
			if (expected != value)
				return false;
			value = next;
			return true;
		}

		void notify_all()
		{
			if (value != hle_locks_t::waiting_for_evaluation)
				waiting = false;
		}
	};

	for (bool accepted : {false, true})
	{
		counter guard{};
		int checks = 0;
		const bool result = hle_locks_t::finalize(guard, [&]
			{
				if (++checks == 1)
					return true;
				guard.waiting = guard.value == hle_locks_t::waiting_for_evaluation;
				pbd::test::check(guard.waiting, "a guest call waits during the second check");
				return accepted;
			});
		pbd::test::check(checks == 2 && result == accepted && !guard.waiting, "release the waiter even on refusal");
		pbd::test::check(guard.value == (accepted ? hle_locks_t::finalized : 0), "only acceptance closes the guard");
	}
}

PBD_TEST(PbdOwnerFlags, RefusingASaveReleasesOnlyTheSavePause)
{
	for (auto before : {empty, empty + cpu_flag::dbg_global_pause, empty + cpu_flag::dbg_pause})
	{
		auto flags = before + cpu_flag::save_pause;
		pbd::test::check(is_paused(flags));
		pbd::test::check((flags - cpu_flag::save_pause) == before);
		flags += cpu_flag::dbg_global_pause;
		pbd::test::check(is_paused(flags - cpu_flag::save_pause));
		flags -= cpu_flag::dbg_global_pause;
		pbd::test::check(is_paused(flags));
	}
}

PBD_TEST(PbdOwnerFlags, ATranslationFailureReleasesDuplicatesOnlyAfterTheRetry)
{
	for (const bool retry_succeeds : {false, true})
	{
		spu_block::translation block;
		{
			spu_block::translation::failure first{&block};
			pbd::test::check(!block.finished);
			if (retry_succeeds)
				block.finish();
			pbd::test::check(block.finished == retry_succeeds);
		}
		pbd::test::check(block.finished);
	}
}

PBD_TEST(PbdOwnerFlags, AWholeSpuImageFillsTheStore)
{
	constexpr unsigned store = 0x40000;
	pbd::test::check(spu_block::segment_size(store, 0, store) == store);
	pbd::test::check(spu_block::segment_size(store, store - 16, 32) == 16);
	pbd::test::check(spu_block::segment_size(store, 0, 0) == 0);
	pbd::test::check(spu_block::segment_size(store, 16, store) == 0);
}

PBD_TEST(PbdOwnerFlags, AFreezeCensusCannotInterruptAResumedOwner)
{
	pbd::requested_snapshot<pbd::freeze_probe::ppu_snapshot> snapshot;
	constexpr auto owner = pbd::supported_game::main_ppu_id;
	bs_t<cpu_flag> flags{};
	if (pbd::freeze_probe::request_registers(owner, snapshot))
		flags += cpu_flag::pending;
	pbd::test::check(pbd::owner_service_entry(flags, false) == pbd::owner_entry::ready);
	pbd::test::check(pbd::freeze_probe::request_registers(owner + 1, snapshot));
	pbd::test::check(pbd::owner_service_entry(cpu_flag::pending, false) == pbd::owner_entry::refuse_flags);
}
