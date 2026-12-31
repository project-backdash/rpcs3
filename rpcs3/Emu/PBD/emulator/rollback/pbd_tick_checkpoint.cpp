#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_recorder.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

void pbd::session_runtime::tick_recorder::capture_checkpoint()
{
	auto& checkpoint = engine.checkpoint;
	if (checkpoint.ring.empty() || (engine.reexecution.active() && !engine.correction.enabled))
		return;
	auto& entry = checkpoint.ring[index % checkpoint.ring.size()];
	// Neither this neutral input nor any unsettled input before it can start a correction.
	// Still hand off the write journal before the peer wait and retire the old slot's image.
	const bool neutral = match.peer.enabled && engine.session.enabled && engine.rows.neutral_at(index) && !engine.throw_break.on &&
	                     match.peer.confirmation.only_neutral_before(index) && !diagnostic_hooks::ledger_delay(engine);
	pbd::stall_metrics::scope measure_capture("checkpoint_capture", neutral ? 0 : checkpoint.pages.bytes());
	if (neutral)
	{
		entry.index = index;
		entry.valid = false;
	}
	else
	{
		fill_checkpoint(entry);
		if (engine.host_timing.enabled)
			engine.host_timing.ring_ns += tick.ring_capture_ns;
	}
	arm_checkpoint(entry);
}

void pbd::session_runtime::tick_recorder::fill_checkpoint(ring_entry& entry)
{
	auto& pages = engine.checkpoint.pages;
	const auto begin = session_clock::now();
	entry.voice_checkpoint_token = pbd::fn_hook::voice_checkpoint_token();
	entry.valid = pages.copy(entry.pages.data());
	const auto pages_done = session_clock::now();
	entry.context = read_context(ppu);
	const auto context_done = session_clock::now();
	entry.index = index;
	entry.counter = row.before_counter;
	entry.carried = engine.carried;
	if (!entry.valid)
		name_unreadable_pages();
	const auto ns = [](session_clock::duration time)
	{
		return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(time).count());
	};
	tick.ring_captured = entry.valid;
	tick.ring_pages_ns = ns(pages_done - begin);
	tick.ring_context_ns = ns(context_done - pages_done);
	tick.ring_capture_ns = ns(session_clock::now() - begin);
	tick.ring_calls = pages.shares();
	tick.ring_bytes = pages.bytes();
}

// An unreadable page fails every capture of the session and every correction after it; the log names the pages once.
void pbd::session_runtime::tick_recorder::name_unreadable_pages()
{
	if (std::exchange(engine.checkpoint.unreadable_named, true))
		return;
	const auto& addresses = engine.checkpoint.pages.addresses();
	std::string pages;
	u32 unreadable = 0;
	for (const u32 page : addresses)
	{
		if (vm::check_addr(page, vm::page_readable))
			continue;
		if (unreadable++ < 16)
			fmt::append(pages, " 0x%08x (%s)", page, vm::check_addr(page, 0) ? "mapped, not readable" : "not mapped");
	}
	pbd_session_log.error("Checkpoint capture failed at boundary %u: %u of %u pages unreadable:%s", index, unreadable,
		addresses.size(), pages);
}

void pbd::session_runtime::tick_recorder::arm_checkpoint(ring_entry& entry)
{
	engine.writes.begin_tick(index, &entry, engine.correction.enabled, tick);
	auto& notes = engine.writes.boundary_notes();
	if (const auto pages = std::exchange(notes.armed_pages, {}); !pages.empty())
	{
		engine.correction.file.write_line(pbd::correction_journal::kind::fault, [&]
			{
				return pbd::correction_journal::arm_line(pages);
			});
	}
	for (const auto& change : notes.remaps)
		engine.correction.file.write(change);
	notes.remaps.clear();
}
