#pragma once

// The steps whose return types are deduced, or that take any callable or slot, are called from several of the
// session's source files, so every caller sees their definitions here.

inline auto pbd::session_runtime::boundary::peer_first_unusable(u32 now)
{
	u32 u = match.peer.scan_from;
	while (u < now && peer_usable(u, now))
		u++;
	return u;
}

// The held lease may cover a whole restore; the core never reacquires it, and owner and voice checks still precede
// every write.
bool pbd::session_runtime::restore_checkpoint_memory_leased(rollback_engine& engine, ppu_thread& ppu, const checkpoint_voice_lease& voice_lease,
	ring_entry& entry, u32 from, auto&& apply_undo, checkpoint_restore_options options, checkpoint_restore_result& result)
{
	auto& checkpoint = engine.checkpoint;
	auto& pacing = engine.pacing;
	if (!voice_lease.owns(ppu))
	{
		result.voice_refused = true;
		return false;
	}
	if (!pbd::fn_hook::voice_restore_history_ok(entry.voice_checkpoint_token, entry.index, from))
	{
		result.voice_history_refused = true;
		return false;
	}
	const auto rewind = [&]
	{
		const auto begin = session_clock::now();
		if (options.count_present_restore && rsx::get_current_renderer() && rsx::get_current_renderer()->ctrl)
		{
			pacing.restores_started.fetch_add(1, std::memory_order_acq_rel);
			result.restore_counted = true;
		}
		result.started = true;
		result.undo_ok = apply_undo();
		if (result.undo_ok)
			result.write_ok = checkpoint.memory.write_pages_except(checkpoint.checkpoint_pages, entry.pages, result.written);
		result.rewind_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
	};
	bool suspend = engine.correction.restore_suspend;
	if (suspend && (ppu.state & cpu_flag::wait))
	{
		if (ppu.check_state())
		{
			suspend = false;
			result.suspend_skipped = "stop_pending";
		}
		else if (ppu.state & cpu_flag::wait)
		{
			suspend = false;
			result.suspend_skipped = "still_waiting";
		}
	}
	if (suspend)
	{
		const auto begin = session_clock::now();
		cpu_thread::suspend_all(&ppu, {}, rewind);
		result.suspend_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
	}
	else
		rewind();
	if (!result.undo_ok || !result.write_ok)
	{
		if (result.restore_counted)
			pacing.restores_started.fetch_sub(1, std::memory_order_acq_rel);
		return false;
	}
	if (options.readback)
	{
		std::vector<u8> bytes;
		const auto begin = session_clock::now();
		result.readback_ok = read_pages(checkpoint.checkpoint_pages, bytes);
		if (result.readback_ok)
			result.readback_spans = checkpoint.memory.byte_differences(checkpoint.checkpoint_pages, entry.pages, bytes, result.readback_diff, result.readback_excluded);
		result.readback_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - begin).count();
	}
	write_context(ppu, entry.context);
	return !options.strict_readback || (result.readback_ok && result.readback_spans.empty());
}

// Both correction and takeover keep their existing lease scope. Their bounded undo traversal, CPU suspension,
// static exclusions, readback and owner restoration all enter the same guarded core in the same order.
bool pbd::session_runtime::restore_checkpoint_memory(rollback_engine& engine, ppu_thread& ppu, ring_entry& entry, u32 from,
	auto&& apply_undo, checkpoint_restore_options options, checkpoint_restore_result& result)
{
	checkpoint_voice_lease voice_lease(ppu);
	return restore_checkpoint_memory_leased(engine, ppu, voice_lease, entry, from, apply_undo, options, result);
}
