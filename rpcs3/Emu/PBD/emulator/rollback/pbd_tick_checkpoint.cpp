#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"

void pbd::session_runtime::tick_dispatch::capture_tick_checkpoint(tick_sample& tick)
{
	if (!engine.checkpoint.ring.empty() && (!engine.reexecution.active || engine.correction.active))
	{
		// Checkpoint this boundary into the ring (no restore). The capture is timed per tick.
		const auto ring_begin = session_clock::now();
		pbd::stall_metrics::scope measure_capture("checkpoint_capture", engine.checkpoint.checkpoint_pages.size() * 4096ull);
		auto& entry = engine.checkpoint.ring[index % engine.checkpoint.ring.size()];
		entry.voice_checkpoint_token = pbd::fn_hook::voice_checkpoint_token();
		bool ok = true;
		u32 calls = 0;
		if (engine.checkpoint.capture_pool)
		{
			ok = engine.checkpoint.capture_pool->run(entry.pages.data());
			calls = static_cast<u32>(engine.checkpoint.capture_pool->threads.size()) + 1;
		}
		else if (!engine.checkpoint.checkpoint_runs.empty())
		{
			for (const auto& run : engine.checkpoint.checkpoint_runs)
			{
				ok = vm::try_read_stream(engine.checkpoint.checkpoint_pages[run.first], entry.pages.data() + u64{run.first} * 4096, run.second * 4096u);
				calls++;
				if (!ok)
					break;
			}
		}
		else
		{
			for (usz i = 0; i < engine.checkpoint.checkpoint_pages.size() && ok; i++)
			{
				ok = vm::try_read_stream(engine.checkpoint.checkpoint_pages[i], entry.pages.data() + i * 4096, 4096);
				calls++;
			}
		}
		const auto ring_pages_done = session_clock::now();
		entry.valid = ok;
		entry.index = index;
		entry.counter = row.before_counter;
		entry.consumer_offset = engine.consumer_offset;
		entry.last_fight_index = engine.last_fight_index;
		const auto ring_context_begin = session_clock::now();
		entry.context = read_context(ppu);
		const auto ring_context_done = session_clock::now();
		entry.previous_held = engine.previous_held;
		tick.ring_captured = ok;
		if (!ok)
		{
			// An unreadable page fails every capture of the session and every correction after it; name the pages once.
			static std::atomic<bool> named{false};
			if (!named.exchange(true))
			{
				std::string pages;
				u32 unreadable = 0;
				for (const u32 page : engine.checkpoint.checkpoint_pages)
				{
					if (vm::check_addr(page, vm::page_readable))
						continue;
					if (unreadable++ < 16)
						fmt::append(pages, " 0x%08x (%s)", page, vm::check_addr(page, 0) ? "mapped, not readable" : "not mapped");
				}
				pbd_session_log.error("Checkpoint capture failed at boundary %u: %u of %u pages unreadable:%s", index, unreadable,
					engine.checkpoint.checkpoint_pages.size(), pages);
			}
		}
		tick.ring_capture_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - ring_begin).count();
		tick.ring_pages_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(ring_pages_done - ring_begin).count();
		tick.ring_context_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(ring_context_done - ring_context_begin).count();
		tick.ring_calls = calls;
		tick.ring_bytes = engine.checkpoint.checkpoint_pages.size() * 4096ull;
		if (engine.host_timing.enabled)
			engine.host_timing.ring_ns += tick.ring_capture_ns;
		arm_tick_checkpoint(tick, entry);
	}
}

void pbd::session_runtime::undo_state::reset_journal(ring_entry& entry)
{
	entry.undo_pages.clear();
	entry.undo_pcs.clear();
	entry.undo_lrs.clear();
	entry.skip_pages.clear();
	entry.skip_pcs.clear();
	entry.undo_bytes.clear();
	entry.undo_overflow = false;
	entry.foreign_pages.clear();
}

void pbd::session_runtime::tick_dispatch::arm_tick_checkpoint(tick_sample& tick, ring_entry& entry)
{
	// A new tick starts: its undo list is rebuilt from the first writes of each page.
	engine.undo.reset_journal(entry);
	engine.undo.tick = index;
	engine.undo.ready = engine.correction.active;
	if (engine.undo.ready)
	{
		tick.faults = static_cast<u32>(engine.fault.events - engine.fault.events_mark);
		tick.fault_ns = engine.fault.capture_ns - engine.fault.capture_ns_mark;
		engine.fault.events_mark = engine.fault.events;
		engine.fault.capture_ns_mark = engine.fault.capture_ns;
		if (!engine.fault.armed_all)
			engine.fault_arm_all();
		else
			engine.fault_rearm();
		if (!engine.fault.log.empty())
		{
			std::vector<std::string> rows;
			{
				fault_guard guard(engine.fault.lock);
				rows.swap(engine.fault.log);
			}
			for (const auto& text : rows)
				engine.correction.file.write(pbd::correction_journal::kind::fault, text.data(), text.size());
		}
	}
}

void pbd::session_runtime::tick_dispatch::capture_replay_checkpoints(tick_sample& tick)
{
	// Finish the requested takeover anchor at the same point as the production rollback checkpoint.
	// Its since-anchor write journal is armed immediately below, before guest execution resumes.
	if (playback.takeover.capture_pending && playback.takeover.capture_index == index)
	{
		if (!capture_takeover(index) && practice.rewind)
		{
			const auto text = fmt::format("{\"type\":\"practice_remember_fallback\",\"boundary\":%u,\"reason\":\"%s\"}\n",
				index, playback.takeover.refusal);
			playback.replay.control_file.write(text.data(), text.size());
			practice.position_remembered();
		}
	}
	// A replay rewind checkpoint asked for at this boundary (rewind_schedule); its journal is armed just below too.
	if (playback.rewind.capture_pending && playback.rewind.capture_index == index)
		rewind_capture(index);
	if (playback.replay.takeover_fast)
	{
		engine.undo.tick = index;
		const bool keep_armed = engine.session.in_match &&
		                        (playback.takeover.fault_armed || tick.fight || playback.takeover.keyframe.valid || !playback.rewind.points.empty());
		if (!keep_armed)
			rewind_clear();
		engine.undo.ready = keep_armed;
		if (keep_armed)
		{
			tick.faults = static_cast<u32>(engine.fault.events - engine.fault.events_mark);
			tick.fault_ns = engine.fault.capture_ns - engine.fault.capture_ns_mark;
			engine.fault.events_mark = engine.fault.events;
			engine.fault.capture_ns_mark = engine.fault.capture_ns;
			if (!engine.fault.armed_all)
				engine.fault_arm_all();
			else
				engine.fault_rearm();
			playback.takeover.fault_armed = true;
		}
		else if (engine.fault.armed_all)
		{
			engine.fault_disarm_all();
			playback.takeover.fault_armed = false;
			playback.takeover.keyframe.valid = false;
			g_pbd_takeover_anchor_live.store(false, std::memory_order_release);
		}
		if (!engine.fault.log.empty())
		{
			std::vector<std::string> rows;
			{
				fault_guard guard(engine.fault.lock);
				rows.swap(engine.fault.log);
			}
			for (const auto& text : rows)
				playback.replay.control_file.write(text.data(), text.size());
		}
	}
}
