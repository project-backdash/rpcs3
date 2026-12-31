#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_match_observer.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/replay/pbd_takeover_restore_steps.h"

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/rollback/pbd_correction_steps.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/emulator/session/pbd_ordinary_metrics.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"
#include "Emu/RSX/RSXThread.h"

#include <string_view>
#include <unordered_set>

namespace pbd::session_runtime
{
	bool takeover_restore_steps::run()
	{
		requested_ns = pbd::steady_ns();
		struct resume_writer
		{
			pbd::undo_restore::writer_pause& pause;
			~resume_writer()
			{
				pause.release();
			}
		} resume{playback.takeover.rewind_pause};

		if (!pbd::undo_restore::restore_anchor(*this))
			return false;
		// Read before the row is built, so the time marks the end of the restore.
		const u64 completed_ns = pbd::steady_ns();
		playback.replay.control_file.write_row([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "takeover_restore")
			        .integer("pass", playback.takeover.restore_pass)
			        .integer("to", playback.takeover.rewind_to)
			        .integer("from", from)
			        .string("action", name(action))
			        .integer("restore_ns", playback.takeover.rewind_ns)
			        .integer("pages", playback.takeover.rewind_pages)
			        .integer("static_bytes", entry.pages.size())
			        .integer("journal_bytes", journal_bytes)
			        .string("bridge", "session_rollback")
			        .integer("bridge_frames", 1)
			        .integer("readback_ns", restored.readback_ns)
			        .integer("suspend_ns", restored.suspend_ns)
			        .integer("undo_excluded_bytes", excluded)
			        .integer("requested_steady_ns", requested_ns)
			        .integer("completed_steady_ns", completed_ns)
			        .line();
			});
		playback.takeover.redispatch = true;
		return true;
	}

	bool takeover_restore_steps::refuse(refusal reason)
	{
		playback.takeover.refusal = reason;
		const u64 lifecycle_now = g_pbd_takeover_lifecycle_syscalls.load(std::memory_order_relaxed);
		const u64 lifecycle_code = g_pbd_takeover_last_lifecycle_syscall.load(std::memory_order_relaxed);
		playback.replay.control_file.write_row([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "takeover_refused")
			        .string("action", name(action))
			        .string("reason", name(reason))
			        .integer("match", a.match)
			        .integer("frame", a.frame)
			        .integer("side", static_cast<u32>(next))
			        .integer("boundary", from)
			        .integer("lifecycle_anchor", a.lifecycle_syscalls)
			        .integer("lifecycle_now", lifecycle_now)
			        .integer("lifecycle_code", lifecycle_code)
			        .line();
			});
		return false;
	}

	bool takeover_restore_steps::wait_until(const auto& predicate)
	{
		const auto begin = session_clock::now();
		while (!predicate())
		{
			if (pbd_emulation_stopping(ppu) || session_clock::now() - begin >= std::chrono::milliseconds(500))
				return false;
			yield_unlocked(ppu);
		}
		return true;
	}

	bool takeover_restore_steps::apply_journal()
	{
		for (const auto& [anchor, k] : plan)
			if (!engine.checkpoint.memory.write_page_except_ranges(anchor->journal.pages[k],
					anchor->journal.bytes.data() + k * 4096, excluded))
				return false;
		return true;
	}

	bool takeover_restore_steps::check_anchor()
	{
		if (engine.rows.practice_continuous && (!engine.rows.practice_anchor.valid || !engine.rows.practice_window.can_branch()))
			return refuse(refusal::rolling_anchor_metadata_unavailable);
		if (!playback.replay.takeover_fast || !entry.valid || entry.index != a.index)
			return refuse(refusal::anchor_missing);
		if (engine.direct_match.enabled() && !engine.direct_match.can_restore_cursor(a.host.cursor))
			return refuse(refusal::direct_replay_cursor_unavailable);
		std::array<be_t<u32>, 2> scene{};
		if (!pbd::guest_memory::read_array(pbd::supported_game::scene_address, scene))
			return refuse(refusal::scene_unreadable);
		if (engine.session.matches != a.match || engine.session.segments.number != a.segment || u32{scene[0]} != a.scene[0] || u32{scene[1]} != a.scene[1])
			return refuse(refusal::session_changed);
		if (engine.battle_clock.anchor() != a.battle_anchor || engine.start.battle_counter != a.battle_counter)
			return refuse(refusal::battle_clock_changed);
		if (engine.writes.counts().remaps != a.fault_remaps)
			return refuse(refusal::mapping_changed);
		if (g_pbd_takeover_lifecycle_syscalls.load(std::memory_order_relaxed) != a.lifecycle_syscalls)
			return refuse(refusal::lifecycle_syscall);
		if (pbd::fn_hook::takeover_counters() != a.fn_counters)
			return refuse(refusal::generator_epoch_changed);

		return true;
	}

	bool takeover_restore_steps::plan_journal()
	{
		// The pages to write back, earliest journal first; a page a newer journal also holds keeps the earlier copy.
		try
		{
			std::unordered_set<u32> seen;
			for (const auto* anchor : journals)
			{
				if (anchor->journal.overflow)
					return refuse(refusal::journal_full);
				journal_bytes += anchor->journal.bytes.size();
				for (usz k = 0; k < anchor->journal.pages.size(); k++)
				{
					const u32 page = anchor->journal.pages[k];
					if (!seen.insert(page).second)
						continue;
					if (!vm::check_addr(page, vm::page_readable | vm::page_writable, 4096))
						return refuse(refusal::journal_page_unmapped);
					plan.emplace_back(anchor, k);
				}
			}
		}
		catch (const std::bad_alloc&)
		{
			return refuse(refusal::journal_plan_allocation_failed);
		}

		return true;
	}

	bool takeover_restore_steps::wait_restore_ready()
	{
		playback.takeover.rewind_pause.request(engine.rows.published.load(std::memory_order_acquire));
		if (!wait_until([&]
				{
					return playback.takeover.rewind_pause.ready();
				}))
			return refuse(refusal::writer_busy);
		// Parked in the frame handshake is the renderer's only idle signal: GET moves on when a command block is fetched,
		// before its commands run, so GET == PUT can hold while the renderer still draws.
		if (!wait_until([&]
				{
					const auto render = rsx::get_current_renderer();
					return !render || !render->ctrl || engine.pacing.handshake_parked.load(std::memory_order_acquire);
				}))
			return refuse(refusal::render_busy);
		if (!wait_until([&]
				{
					return guest_locks_free();
				}))
			return refuse(refusal::guest_locks_busy);

		return true;
	}

	// Voice checks can refuse a rewind before it touches memory. The shared restore marks
	// started before attempting the journal, then writes static pages, reads them back and
	// restores the PPU context. Even a strict readback failure can leave registers changed,
	// so restore_anchor stops playback on any failure once started is set.
	bool takeover_restore_steps::restore_memory()
	{
		restore_begin = session_clock::now();
		if (!restore_checkpoint_memory(engine.restore_target(), ppu, entry, from, [&]()
				{
					return apply_journal();
				},
				{.readback = true, .strict_readback = true, .count_present_restore = engine.correction.frames == replayed_frames::withheld}, restored))
		{
			if (restored.voice_refused)
				return refuse(refusal::voice_restore_refused);
			if (restored.voice_history_refused)
				return refuse(refusal::voice_history_changed);
			if (!restored.undo_ok || !restored.write_ok)
				return refuse(refusal::restore_write_failed);
			return refuse(refusal::static_readback_failed);
		}

		restore_core_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - restore_begin).count();
		return true;
	}

	void takeover_restore_steps::stop_failed_restore()
	{
		defer_guard_end(engine, name(playback.takeover.refusal));
		// The observer's end scope parks the gameplay owner after this callback's temporary restore leases unwind.
		engine.session.failstop = true;
		playback.replay.paused = false;
		playback.replay.step = false;
	}

	bool takeover_restore_steps::restore_host_state()
	{
		if (engine.direct_match.enabled())
		{
			if (!engine.direct_match.restore_cursor(a.host.cursor) ||
				(next != pbd::replay_takeover::owner::recording &&
					!engine.direct_match.set_continuation(engine.generation, static_cast<pbd::replay_continuation>(next))))
				return refuse(refusal::direct_replay_cursor_restore_failed);
		}
		load_takeover_host(a.host);
		// The entry's values, not the slot's: the checkpoint was taken inside the tick, after its counter and its fight were
		// read. The slot was filled earlier, so that it can undo the takeover's own action.
		engine.carried = entry.carried;
		engine.correction.marker.published = false;
		// Only the anchor tick runs again before live rendering resumes, however far the restore went back.
		mark_replayed_frames(engine.correction, engine.pacing, 1);
		engine.battle_clock.begin_tick(a.index);
		if (engine.battle_clock.running() && !engine.battle_clock.write_frame_start(a.index))
			return refuse(refusal::frame_start_write_failed);

		return true;
	}

	bool takeover_restore_steps::rewind_record_writer()
	{
		const u32 request = playback.takeover.rewind_request.load(std::memory_order_relaxed) + 1;
		playback.takeover.rewind_to = a.index;
		playback.takeover.rewind_from = from;
		playback.takeover.rewind_pass = ++playback.takeover.restore_pass;
		playback.takeover.rewind_pages = static_cast<u32>(plan.size());
		playback.takeover.rewind_ns = restore_core_ns;
		auto& recorded = playback.takeover.rewind_action;
		recorded.fill(0);
		std::string_view(name(action)).copy(recorded.data(), recorded.size() - 1);
		if (engine.rows.practice_continuous)
			engine.rows.practice_rewind_prefix = engine.rows.practice_anchor.prefix;
		engine.rows.publish(a.index);
		pbd::match_observer::rewind();
		playback.takeover.rewind_request.store(request, std::memory_order_release);
		playback.takeover.rewind_pause.release();
		if (!wait_until([&]
				{
					return playback.takeover.rewind_ack.load(std::memory_order_acquire) == request;
				}))
			return refuse(refusal::writer_rewind_timeout);

		return true;
	}

	bool takeover_restore_steps::discard_future_history()
	{
		// Correction keeps the window-start tick observation; only rows after the anchor are discarded.
		if (engine.rows.practice_continuous)
		{
			if (!engine.rows.practice_window.begin_branch() || !engine.rows.practice_window.claim(a.index, a.index))
				return refuse(refusal::rolling_branch_refused);
			engine.rows.claim_sample(a.index) = {};
			engine.rows.claim_tick(a.index) = engine.rows.practice_anchor.tick;
			engine.rows.claim_match(a.index) = engine.rows.practice_anchor.match;
			engine.rows.claim_neutral(a.index) = engine.rows.practice_anchor.neutral;
			engine.rows.claim_start_executed(a.index) = engine.rows.practice_anchor.start;
			engine.rows.owner_totals = engine.rows.practice_anchor.prefix;
		}
		for (u32 t = a.index + 1; !engine.rows.practice_continuous && t < from && t < engine.rows.extent(); t++)
		{
			engine.rows.claim_sample(t) = {};
			engine.rows.claim_tick(t) = {};
		}

		return true;
	}

	void takeover_restore_steps::resume_input_capture()
	{
		engine.next_index = a.index + 1;
		engine.update_active = false;
		// A capture asked for at the boundary being left would describe a moment that no longer exists.
		playback.takeover.capture_pending = false;
		playback.rewind.capture_pending = false;
		engine.writes.resume_tick(a.index, nullptr);
		playback.takeover.fault_armed = true;
		playback.takeover.ignore_pad_until_release = true;
		if (playback.replay.controls)
			playback.replay.viewer.barrier(pbd_local_pad_word());
		if (practice.enabled)
			practice.restore_route_for_bridge(a.practice_route);
		playback.replay.paused = false;
		if (playback.replay.controls)
			pbd::practice::native::frame_restore(a.frame_state);
		playback.replay.step = false;
		playback.replay.speed = 0;
		apply_speed();
	}

	void takeover_restore_steps::start_restore_bridge()
	{
		// Resume through the correction path, so the remaining input-callback stages run as the replacement row and
		// the selected source goes live at T+1.
		auto& first = engine.rows.claim_sample(a.index);
		first = {};
		first.entry_seen = true;
		first.entry_r1 = ppu.gpr[1];
		first.before_read = true;
		first.before_counter = entry.counter;
		engine.reexecution.begin(a.index);
		playback.takeover.bridge.active = true;
		playback.takeover.bridge.from = from;
		playback.takeover.bridge.next = next;
		playback.takeover.bridge.taken = a.host.replay_taken;
		playback.takeover.bridge.saved_correct = engine.correction.enabled;
		engine.correction.enabled = true;
		engine.correction.window.aim(a.index + 1, 1, true);
		engine.correction.window.start();
		engine.correction.begin = session_clock::now();
		engine.correction.marker.restore_steady_ns = pbd::steady_ns();
		engine.stage = 1;
		prepare_replayed_frames(engine.correction.frames, engine.pacing, false);
		pbd::ordinary_metrics::rewind_frames(entry.counter);
		pbd::frame_presentation::flip_base.fetch_sub(from - a.index, std::memory_order_release);
		pbd::frame_presentation::mark_input(entry.counter);
		pbd::frame_presentation::mark_logical(entry.counter, a.segment, false, a.index);
		if (playback.replay.vblank)
			engine.pacing.grant();
	}
} // namespace pbd::session_runtime
