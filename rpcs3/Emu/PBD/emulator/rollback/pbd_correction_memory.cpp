#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_correction_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/RSX/RSXThread.h"

namespace
{
	// Why a restore failed: the reason in the correction's row and the reason the run ends with.
	struct restore_failure
	{
		const char* row;
		const char* run;
	};
	restore_failure failure_of(const pbd::session_runtime::checkpoint_restore_result& restored) noexcept
	{
		if (restored.voice_refused)
			return {"voice_restore_refused", "voice_restore_refused"};
		if (restored.voice_history_refused)
			return {"voice_foreign_claim_rewound", "voice_foreign_claim_rewound"};
		if (!restored.undo_ok)
			return {"undo_restore_failed", "correction_undo_failed"};
		return {"restore_write_failed", "correction_restore_write_failed"};
	}

	// Every page that tick wrote is in its journal, with the bytes it held before and the code that wrote it.
	bool journal_complete(const pbd::session_runtime::ring_entry& entry, u32 tick) noexcept
	{
		const usz pages = entry.undo_pages.size();
		return entry.valid && entry.index == tick && !entry.undo_overflow && entry.undo_bytes.size() == pages * 4096 &&
		       entry.undo_pcs.size() == pages && entry.undo_lrs.size() == pages;
	}
} // namespace

bool pbd::session_runtime::apply_undo(undo_walk& undo, checkpoint_memory_writer& memory, std::span<const ring_entry> ring, u32 first, u32 index)
{
	if (first > index || (first != index && ring.empty()))
		return false;
	// Validate the whole window before writing; an earlier missing journal must never leave a partial rewind.
	// Keep only the earliest preimage of each page, in the same final-write order as the full rewind.
	for (u32 t = first; t < index; ++t)
	{
		const auto& e = ring[t % ring.size()];
		if (!journal_complete(e, t) || !undo.plan.append(t, e.undo_pages))
			return false;
	}
	for (u32 t = index; t-- > first;)
		for (u32 f : ring[t % ring.size()].foreign_pages)
			undo.foreign.push_back({f, t});
	const auto copies = undo.plan.copies();
	for (auto copy = copies.rbegin(); copy != copies.rend(); ++copy)
	{
		const auto& e = ring[copy->journal % ring.size()];
		const auto k = copy->slot;
		if (!memory.write_page_except_ranges(copy->address, e.undo_bytes.data() + k * 4096, undo.excluded))
			return false;
		undo.written.push_back({copy->address, e.undo_pcs[k], e.undo_lrs[k], copy->journal});
	}
	return true;
}

void pbd::session_runtime::correction_steps::write_summary(const restore_report& report, const char* refusal)
{
	auto& correction = engine.correction;
	const auto& undo = correction.undo;
	const auto& memory = report.memory;
	const auto& locks = correction.locks;
	if (!locks.free && learned())
	{
		// The journal already keeps the address, owner and waiter count of each lock.
		pbd_session_log.warning("%u guest locks still busy before the restore at boundary %u after %u us%s.", locks.busy.count,
			index, locks.wait_ns / 1000, match.peer.enabled ? "; peer correction proceeds" : "");
	}
	correction_journal::restore_record record{};
	record.published = engine.rows.published.load();
	const auto fault = engine.writes.counts();
	record.at = correction.window.at();
	record.depth = correction.window.depth();
	record.predicted = diagnostic_hooks::predicted_word(engine);
	record.locks_free = locks.free;
	record.locks_wait_ns = locks.wait_ns;
	record.locks_forced = locks.forced;
	record.suspend_ns = memory.suspend_ns;
	record.written = memory.written;
	record.readback_ok = memory.started && memory.readback_ok;
	record.differing = memory.readback_diff;
	record.excluded = memory.readback_excluded;
	record.restore_ns = report.restore_ns;
	record.rewind_ns = memory.rewind_ns;
	record.readback_ns = memory.readback_ns;
	record.rearm_ns = report.rearm_ns;
	record.checked = report.checked;
	record.exclusion_ranges = engine.checkpoint.exclusion_file_ranges;
	record.applied = undo.written.size();
	record.available = undo.plan.candidates();
	record.duplicates = record.available - undo.plan.copies().size();
	record.undo_excluded = undo.excluded;
	record.saves = fault.saves;
	record.overflows = fault.overflows;
	record.captures = fault.captures;
	record.foreign = fault.foreign;
	record.foreign_pages = fault.foreign_pages;
	record.shared = fault.shared;
	record.armed = fault.armed_pages;
	record.capture_ns = fault.capture_ns;
	record.arm_ns = fault.arm_ns;
	record.arm_calls = fault.arm_calls;
	record.remaps = fault.remaps;
	record.remapped = fault.remapped_since(correction.window.first());
	if (record.remapped)
		pbd_session_log.warning("Correction at boundary %u goes back across a change of the memory map in tick %u.", index, fault.last_remap_tick);
	record.cid = match.peer.prediction.corrections;
	record.marker = correction.marker.published ? static_cast<s32>(correction.marker.slot) : -1;
	record.ended = report.rsx_ended;
	record.skipped = report.rsx_skipped;
	record.parked = report.rsx_parked;
	record.get = report.rsx_get;
	record.put = report.rsx_put;
	correction.file.write(record, {refusal, memory.suspend_skipped, locks.busy.items(), memory.readback_spans, undo.written, undo.foreign});
}

// Where the renderer stands at the restore. The restore does not wait for it: a frame that it still draws from the pages
// that go back is withheld (see pbd_replay_pacing.h).
void pbd::session_runtime::correction_steps::note_renderer(restore_report& report)
{
	auto& pacing = engine.pacing;
	auto& marker = engine.correction.marker;
	marker.published = false;
	pacing.replay_completed.store(0, std::memory_order_relaxed);
	if (const auto render = rsx::get_current_renderer(); render && render->ctrl)
	{
		report.rsx_parked = pacing.handshake_parked.load(std::memory_order_acquire);
		report.rsx_get = +render->ctrl->get;
		report.rsx_put = +render->ctrl->put;
	}
	report.rsx_ended = pacing.frames_ended.load(std::memory_order_acquire);
	report.rsx_skipped = pacing.frames_skipped.load(std::memory_order_relaxed);
	marker.restore_steady_ns = pbd::steady_ns();
}

void pbd::session_runtime::correction_steps::wait_locks()
{
	pbd::stall_metrics::scope measure_wait("correction_guest_locks_wait");
	// Wait briefly for guest locks; peer restores exclude lock words and foreign-owned data.
	// See docs/design/rollback-memory.md.
	const bool online = match.peer.enabled;
	auto& locks = engine.correction.locks;
	locks.observe(guest_locks_free());
	locks.wait_ns = 0;
	locks.busy.count = 0;
	locks.forced = false;
	if (locks.free || !learned())
		return;

	const auto begin = session_clock::now();
	locks.busy = busy_guest_locks();
	const auto limit = locks.limit(online);
	// The thread that holds one of them may be at an exclusive store, which waits for this thread's share of the memory lock.
	while (!locks.free && session_clock::now() - begin < limit)
	{
		yield_unlocked(ppu);
		locks.observe(guest_locks_free());
	}
	locks.wait_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
	if (locks.free)
		return;

	locks.busy = busy_guest_locks();
	if (online)
		locks.force_restore();
}

bool pbd::session_runtime::correction_steps::restore_memory(ring_entry& entry, restore_report& report)
{
	pbd::stall_metrics::scope measure_restore("checkpoint_restore", entry.pages.size());
	const auto& correction = engine.correction;
	constexpr u32 first_checked = 4;
	report.checked =
		correction.check == restore_check::every || (correction.check == restore_check::first_four && match.peer.prediction.corrections <= first_checked);
	const bool memory_ok = restore_checkpoint_memory(engine.restore_target(), ppu, entry, index, [&]()
		{
			return apply_undo(engine.correction.undo, engine.checkpoint.memory, engine.checkpoint.ring, correction.window.first(), index);
		},
		{.readback = report.checked, .strict_readback = false, .count_present_restore = correction.frames == replayed_frames::withheld}, report.memory);
	if (!memory_ok)
	{
		engine.correction.window.stop();
		const auto failure = failure_of(report.memory);
		write_summary(report, failure.row);
		if (report.memory.voice_refused && pbd_emulation_stopping(ppu))
			finish(emulation_stopped);
		else
			fail(failure.run);
	}
	return memory_ok;
}
