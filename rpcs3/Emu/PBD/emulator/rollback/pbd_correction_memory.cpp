#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"

namespace
{
	struct correction_history
	{
		const pbd::replay_pacing::channel& pacing;
		pbd::session_runtime::correction_state& correction;
		pbd::session_runtime::checkpoint_state& checkpoint;
		const u32 index;
		bool apply()
		{
			// Re-check the renderer's park at the owned memory-write point. A submit that raced the
			// earlier sample is represented by the exact-withhold marker published for this restore.
			if (correction.render.waited && correction.render.wait_ok && !correction.render.rsx_parked &&
				!pacing.handshake_parked.load(std::memory_order_acquire))
			{
				correction.render.safe_point_stale = true;
				correction.render.safe_point_stale_total++;
			}
			// Validate the whole window before writing; an earlier missing journal must never leave a partial rewind.
			// Keep only the earliest preimage of each page, in the same final-write order as the full rewind.
			auto& undo = correction.undo_restore_plan;
			for (u32 t = index - correction.depth; t < index; ++t)
			{
				const auto& e = checkpoint.ring[t % checkpoint.ring.size()];
				if (!e.valid || e.index != t || e.undo_overflow || e.undo_bytes.size() != e.undo_pages.size() * 4096ull ||
					e.undo_pcs.size() != e.undo_pages.size() || e.undo_lrs.size() != e.undo_pages.size() ||
					!undo.append(t, e.undo_pages, true))
					return false;
			}
			for (u32 t = index; t-- > index - correction.depth;)
			{
				auto& e = checkpoint.ring[t % checkpoint.ring.size()];
				if (!e.valid || e.index != t || e.undo_overflow)
					return false;
				for (u32 f : e.foreign_pages)
					correction.foreign_pages.push_back({f, t});
				for (usz k = 0; k < e.skip_pages.size(); k++)
					correction.skip_pages.push_back({e.skip_pages[k], e.skip_pcs[k], t});
			}
			const auto copies = undo.copies();
			for (auto copy = copies.rbegin(); copy != copies.rend(); ++copy)
			{
				const auto& e = checkpoint.ring[copy->journal % checkpoint.ring.size()];
				const auto k = copy->slot;
				if (!checkpoint.memory.write_page_except_ranges(copy->address, e.undo_bytes.data() + k * 4096, correction.undo_excluded))
					return false;
				correction.undo_pages.push_back({copy->address, e.undo_pcs[k], e.undo_lrs[k], copy->journal});
				correction.undo_applied++;
			}
			return true;
		}
	};

	// Writes rows as "[a,b],[c,d]", the journal's form for a page list.
	template <usz N>
	std::string& append_rows(std::string& text, const std::vector<std::array<u32, N>>& rows)
	{
		for (usz i = 0; i < rows.size(); ++i)
		{
			text += i ? ",[" : "[";
			for (usz k = 0; k < N; ++k)
			{
				if (k)
					text += ',';
				fmt::append(text, "%u", rows[i][k]);
			}
			text += ']';
		}
		return text;
	}
} // namespace

bool pbd::session_runtime::tick_dispatch::apply_correction_undo()
{
	return correction_history{engine.pacing, engine.correction, engine.checkpoint, index}.apply();
}

void pbd::session_runtime::tick_dispatch::write_correction_summary(const char* reason)
{
	auto& text = engine.correction.row_text;
	const auto published_before = engine.published.load();
	text.clear();
	fmt::append(text,
		"{\"type\":\"correction\",\"correct_at\":%u,\"depth\":%u,\"predict_raw\":%u,\"restored\":%s,\"reason\":%s,\"locks_free\":%s,\"locks_wait_ns\":%u,\"locks_busy\":[%s],\"locks_forced\":%s,\"suspend_ns\":%u,\"suspend_skipped\":%s,"
		"\"restored_bytes\":%u,\"readback_ok\":%s,\"readback_differing_bytes\":%u,\"readback_differing_excluded_bytes\":%u,\"readback_spans\":[%s],\"restore_ns\":%u,\"rewind_ns\":%u,\"readback_ns\":%u,\"rearm_ns\":%u,\"readback_checked\":%s,\"exclusion_file_ranges\":%u,"
		"\"undo_pages_applied\":%u,\"undo_pages_available\":%u,\"undo_duplicates_omitted\":%u,\"undo_restore\":\"%s\",\"undo_excluded_bytes\":%u,\"undo_saves_total\":%u,\"undo_hook\":\"interpreter_store_sites_hle_untracked\",\"undo_overflows\":%u,\"undo_pages\":[",
		engine.correction.at, engine.correction.depth, diagnostic_hooks::predicted_word(engine), json_bool(!reason), nullable_quoted(reason), json_bool(engine.correction.locks.free), engine.correction.locks.wait_ns, engine.correction.locks.busy, json_bool(engine.correction.locks.forced), engine.correction.suspend_ns, nullable_quoted(engine.correction.suspend_skipped),
		engine.correction.written, json_bool(engine.correction.readback.ok), engine.correction.readback.diff, engine.correction.readback.excluded,
		engine.correction.readback.spans, engine.correction.restore_ns, engine.correction.rewind_ns, engine.correction.readback.ns, engine.correction.rearm_ns, json_bool(engine.correction.readback.checked), engine.checkpoint.exclusion_file_ranges,
		engine.correction.undo_applied, engine.correction.undo_restore_plan.candidates(), engine.correction.undo_restore_plan.candidates() - engine.correction.undo_restore_plan.copies().size(),
		"unique", engine.correction.undo_excluded, engine.undo.saves, engine.undo.overflows);
	append_rows(text, engine.correction.undo_pages) += "],\"undo_library_skipped\":[";
	append_rows(text, engine.correction.skip_pages);
	fmt::append(text,
		"],\"published_before\":%u,\"capture\":\"%s\",\"fault_captures\":%u,\"fault_foreign\":%u,\"fault_foreign_pages\":%u,\"fault_armed_pages\":%u,\"fault_capture_ns\":%u,\"fault_arm_ns\":%u,\"fault_arm_calls\":%u,\"fault_remaps\":%u,\"undo_foreign_pages\":[",
		published_before, "fault", engine.fault.captures, engine.fault.foreign, engine.fault.foreign_pages, engine.fault.armed_pages, engine.fault.capture_ns, engine.fault.arm_ns, engine.fault.arm_calls, engine.fault.remaps);
	append_rows(text, engine.correction.foreign_pages);
	fmt::append(text,
		"],\"cid\":%u,\"marker\":%d,\"rsx_ended\":%u,\"rsx_skipped\":%u,\"rsx_parked\":%u,\"rsx_get\":%u,\"rsx_put\":%u,\"render_waited\":%s,\"render_wait_ok\":%s,\"render_wait_ns\":%u,"
		"\"safe_point_stale\":%s}\n",
		match.peer.corrections, engine.correction.render.marker_published ? static_cast<s32>(engine.correction.render.marker_slot) : -1,
		engine.correction.render.rsx_ended, engine.correction.render.rsx_skipped, engine.correction.render.rsx_parked, engine.correction.render.rsx_get, engine.correction.render.rsx_put,
		json_bool(engine.correction.render.waited), json_bool(engine.correction.render.wait_ok), engine.correction.render.wait_ns,
		json_bool(engine.correction.render.safe_point_stale));
	engine.correction.file.write(pbd::correction_journal::kind::correction, text.data(), text.size());
}

void pbd::session_runtime::tick_dispatch::wait_correction_renderer()
{
	pbd::stall_metrics::scope measure_wait("correction_renderer_wait");
	// Renderer state at the restore and the optional bounded renderer wait, which runs before the voice gate and rewind
	// and never waits for the marker itself.
	engine.correction.render.waited = false;
	engine.correction.render.wait_ok = false;
	engine.correction.render.wait_ns = 0;
	engine.correction.render.marker_published = false;
	engine.correction.render.safe_point_stale = false;
	engine.pacing.replay_completed.store(0, std::memory_order_relaxed);
	if (const auto render = rsx::get_current_renderer(); render && render->ctrl)
	{
		// Parked in the frame handshake is the renderer's only idle signal: GET is published when a command block is
		// fetched, before its commands run, so GET == PUT can hold while the renderer is still drawing.
		const auto render_idle = [&pacing = engine.pacing]()
		{
			return pacing.handshake_parked.load(std::memory_order_acquire) != 0;
		};
		if (engine.correction.render.wait_ms && engine.correction.withhold_exact && engine.correction.replay_skip_draws)
		{
			engine.correction.render.waited = true;
			const auto wait_begin = session_clock::now();
			const auto wait_limit = std::chrono::milliseconds(engine.correction.render.wait_ms);
			while (!(engine.correction.render.wait_ok = render_idle()))
			{
				if ((ppu.state & (cpu_flag::exit + cpu_flag::req_exit)) || Emu.IsStopped() || session_clock::now() - wait_begin >= wait_limit)
					break;
				std::this_thread::yield();
			}
			engine.correction.render.wait_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - wait_begin).count();
		}
		engine.correction.render.rsx_parked = engine.pacing.handshake_parked.load(std::memory_order_acquire);
		engine.correction.render.rsx_get = +render->ctrl->get;
		engine.correction.render.rsx_put = +render->ctrl->put;
	}
	engine.correction.render.rsx_ended = engine.pacing.frames_ended.load(std::memory_order_acquire);
	engine.correction.render.rsx_skipped = engine.pacing.frames_skipped.load(std::memory_order_relaxed);
	engine.correction.render.restore_steady_ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void pbd::session_runtime::tick_dispatch::wait_correction_locks()
{
	pbd::stall_metrics::scope measure_wait("correction_guest_locks_wait");
	// Wait briefly for guest locks; peer restores exclude lock words and foreign-owned data.
	// See docs/design/rollback-memory.md.
	engine.correction.locks.free = guest_locks_free();
	engine.correction.locks.wait_ns = 0;
	engine.correction.locks.busy.clear();
	engine.correction.locks.forced = false;
	if (!engine.correction.locks.free && (match.peer.enabled || diagnostic_hooks::ledger_delay(engine)))
	{
		const auto wait_begin = session_clock::now();
		engine.correction.locks.busy = guest_locks_busy_text();
		const auto limit = match.peer.enabled && engine.correction.locks.busy == engine.correction.locks.forced_signature ? std::chrono::milliseconds(0) : std::chrono::milliseconds(30);
		while (!engine.correction.locks.free && session_clock::now() - wait_begin < limit)
		{
			std::this_thread::yield();
			engine.correction.locks.free = guest_locks_free();
		}
		engine.correction.locks.wait_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - wait_begin).count();
		if (!engine.correction.locks.free)
		{
			engine.correction.locks.busy = guest_locks_busy_text();
			pbd_session_log.warning("Guest locks still busy before the restore at boundary %u after %u us: [%s]%s.", index,
				engine.correction.locks.wait_ns / 1000, engine.correction.locks.busy, match.peer.enabled ? "; peer correction proceeds" : "");
			if (match.peer.enabled)
			{
				engine.correction.locks.forced = true;
				engine.correction.locks.forced_signature = engine.correction.locks.busy;
			}
		}
	}
}

bool pbd::session_runtime::tick_dispatch::restore_correction_memory(ring_entry& entry)
{
	pbd::stall_metrics::scope measure_restore("checkpoint_restore", entry.pages.size());
	engine.correction.readback.diff = engine.correction.readback.excluded = 0; // Counters are per correction.
	constexpr u32 first_checked = 4;
	const auto check = engine.correction.readback.check;
	engine.correction.readback.checked = check == restore_check::every || (check == restore_check::first_four && match.peer.corrections <= first_checked);
	checkpoint_restore_result restored{};
	const bool memory_ok = restore_checkpoint_memory(engine, ppu, entry, index, [&]()
		{
			return apply_correction_undo();
		},
		{engine.correction.readback.checked, false, engine.correction.withhold_exact && engine.correction.replay_skip_draws}, restored);
	engine.correction.written = restored.written;
	engine.correction.rewind_ns = restored.rewind_ns;
	engine.correction.readback.ns = restored.readback_ns;
	engine.correction.readback.ok = restored.readback_ok;
	engine.correction.readback.diff = restored.readback_diff;
	engine.correction.readback.excluded = restored.readback_excluded;
	engine.correction.readback.spans = std::move(restored.readback_spans);
	engine.correction.suspend_ns = restored.suspend_ns;
	engine.correction.suspend_skipped = restored.suspend_skipped;
	if (!memory_ok)
	{
		engine.correction.phase = 2;
		const char* reason = restored.voice_refused         ? "voice_restore_refused" :
		                     restored.voice_history_refused ? "voice_foreign_claim_rewound" :
		                     restored.undo_ok               ? "restore_write_failed" :
		                                                      "undo_restore_failed";
		write_correction_summary(reason);
		fail(restored.voice_refused         ? "voice_restore_refused" :
			 restored.voice_history_refused ? "voice_foreign_claim_rewound" :
			 restored.undo_ok               ? "correction_restore_write_failed" :
											  "correction_undo_failed");
		return true;
	}

	return false;
}
