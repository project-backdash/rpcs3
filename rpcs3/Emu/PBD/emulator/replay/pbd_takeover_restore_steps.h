#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::session_runtime
{
	struct takeover_restore_steps : boundary
	{
		takeover_anchor& a;
		std::span<takeover_anchor* const> journals;
		const char* action;
		u32 side, from;
		ring_entry& entry;
		u64 requested_ns = 0, journal_bytes = 0, excluded = 0, restore_core_ns = 0;
		u32 audit_pages = 0;
		std::vector<std::pair<const takeover_anchor*, usz>> plan;
		checkpoint_restore_result restored{};
		session_clock::time_point restore_begin{};
		takeover_restore_steps(boundary call, takeover_anchor& anchor, std::span<takeover_anchor* const> history,
			const char* operation, u32 port, u32 at)
			: boundary(call), a(anchor), journals(history), action(operation), side(port), from(at), entry(anchor.checkpoint) {}
		bool run()
		{
			requested_ns = pbd::frame_presentation::tag_trace::now_ns();

			if (!pbd::undo_restore::restore_anchor(*this))
				return false;
			const auto text = fmt::format("{\"type\":\"takeover_restore\",\"pass\":%u,\"to\":%u,\"from\":%u,\"action\":\"%s\",\"restore_ns\":%u,\"pages\":%u,\"static_bytes\":%u,\"journal_bytes\":%u,\"audit_pages\":%u,\"bridge\":\"session_rollback\",\"bridge_frames\":1,\"readback_ns\":%u,\"suspend_ns\":%u,\"undo_excluded_bytes\":%u,\"requested_steady_ns\":%u,\"completed_steady_ns\":%u}\n",
				playback.takeover.restore_pass, playback.takeover.rewind_to, from, action, playback.takeover.rewind_ns, playback.takeover.rewind_pages,
				entry.pages.size(), journal_bytes, audit_pages,
				restored.readback_ns, restored.suspend_ns, excluded, requested_ns, pbd::frame_presentation::tag_trace::now_ns());
			playback.replay.control_file.write(text.data(), text.size());
			playback.takeover.redispatch = true;
			return true;
		}

		bool refuse(const char* reason)
		{
			playback.takeover.refusal = reason;
			const u64 lifecycle_now = g_pbd_takeover_lifecycle_syscalls.load(std::memory_order_relaxed);
			const u64 lifecycle_code = g_pbd_takeover_last_lifecycle_syscall.load(std::memory_order_relaxed);
			const auto text = fmt::format("{\"type\":\"takeover_refused\",\"action\":\"%s\",\"reason\":\"%s\",\"match\":%u,\"frame\":%u,\"side\":%u,\"boundary\":%u,\"lifecycle_anchor\":%llu,\"lifecycle_now\":%llu,\"lifecycle_code\":%llu}\n",
				action, reason, a.match, a.frame, side, from, a.lifecycle_syscalls, lifecycle_now, lifecycle_code);
			playback.replay.control_file.write(text.data(), text.size());
			return false;
		}

		bool wait_until(const auto& predicate)
		{
			const auto begin = session_clock::now();
			while (!predicate())
			{
				if (pbd_emulation_stopping(ppu) || session_clock::now() - begin >= std::chrono::milliseconds(500))
					return false;
				std::this_thread::yield();
			}
			return true;
		}

		bool apply_journal()
		{
			for (const auto& [journal, k] : plan)
				if (!engine.checkpoint.memory.write_page_except_ranges(journal->journal_pages[k], journal->journal_bytes.data() + k * 4096, excluded))
					return false;
			return true;
		}

		bool check_anchor()
		{
			if (engine.history.practice_continuous && (!engine.history.practice_anchor.valid || !engine.history.practice_window.can_branch()))
				return refuse("rolling_anchor_metadata_unavailable");
			if (!playback.replay.takeover_fast || !a.valid || !entry.valid || entry.index != a.index)
				return refuse("anchor_missing");
			if (engine.direct_match.enabled() && !engine.direct_match.can_restore_cursor(a.host.cursor))
				return refuse("direct_replay_cursor_unavailable");
			std::array<be_t<u32>, 2> scene{};
			if (!vm::try_access(pbd::supported_game::scene_address, scene.data(), sizeof(scene), false))
				return refuse("scene_unreadable");
			if (engine.session.matches != a.match || engine.session.segments.number != a.segment || u32{scene[0]} != a.scene[0] || u32{scene[1]} != a.scene[1])
				return refuse("session_changed");
			if (engine.battle_clock.anchor != a.battle_anchor || initial_state().battle_counter != a.battle_counter)
				return refuse("battle_clock_changed");
			if (engine.fault.remaps != a.fault_remaps)
				return refuse("mapping_changed");
			if (g_pbd_takeover_lifecycle_syscalls.load(std::memory_order_relaxed) != a.lifecycle_syscalls)
				return refuse("lifecycle_syscall");
			if (pbd::fn_hook::takeover_counters() != a.fn_counters)
				return refuse("generator_epoch_changed");

			return true;
		}

		bool plan_journal()
		{
			// The pages to write back, earliest journal first; a page a newer journal also holds keeps the earlier copy.
			try
			{
				std::unordered_set<u32> seen;
				for (const auto* journal : journals)
				{
					if (journal->overflow)
						return refuse("journal_full");
					journal_bytes += journal->journal_bytes.size();
					for (usz k = 0; k < journal->journal_pages.size(); k++)
					{
						const u32 page = journal->journal_pages[k];
						if (!seen.insert(page).second)
							continue;
						if (!vm::check_addr(page, vm::page_readable | vm::page_writable, 4096))
							return refuse("journal_page_unmapped");
						plan.emplace_back(journal, k);
					}
				}
			}
			catch (...)
			{
				return refuse("journal_plan_allocation_failed");
			}

			return true;
		}

		bool wait_restore_ready()
		{
			if (!wait_until([&]
					{
						return engine.written_through.load(std::memory_order_acquire) == engine.published.load(std::memory_order_acquire);
					}))
				return refuse("writer_busy");
			// The renderer is idle only when parked in the frame handshake (GET runs ahead of execution; see
			// wait_correction_renderer).
			if (!wait_until([&]
					{
						const auto render = rsx::get_current_renderer();
						return !render || !render->ctrl || engine.pacing.handshake_parked.load(std::memory_order_acquire);
					}))
				return refuse("render_busy");
			if (!wait_until([&]
					{
						return guest_locks_free();
					}))
				return refuse("guest_locks_busy");

			return true;
		}

		bool restore_memory()
		{
			restore_begin = session_clock::now();
			if (!restore_checkpoint_memory(engine, ppu, entry, from, [&]()
					{
						return apply_journal();
					},
					{true, true, engine.correction.withhold_exact && engine.correction.replay_skip_draws}, restored))
			{
				if (restored.voice_refused)
					return refuse("voice_restore_refused");
				if (restored.voice_history_refused)
					return refuse("voice_history_changed");
				if (!restored.undo_ok || !restored.write_ok)
					return refuse("restore_write_failed");
				return refuse("static_readback_failed");
			}

			restore_core_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - restore_begin).count();
			return true;
		}

		void stop_failed_restore()
		{
			engine.session.pending_end = guard_failed;
			// The observer's end scope parks the gameplay owner after this callback's temporary restore leases unwind.
			engine.session.failstop = true;
			match.peer.fault = playback.takeover.refusal.c_str();
			playback.replay.paused = false;
			playback.replay.step = false;
			finish(guard_failed);
		}

		void audit_restore()
		{
			if (playback.takeover.audit)
			{
				const bool first = std::find(playback.takeover.audit_restored.begin(), playback.takeover.audit_restored.end(), a.index) == playback.takeover.audit_restored.end();
				const auto stem = first ? fmt::format("memdump-restored-%u", a.index) :
				                          fmt::format("memdump-restored-%u-pass%u", a.index, playback.takeover.restore_pass + 1);
				audit_pages = write_memdump(engine.checkpoint.capture_directory / stem);
				if (first)
					playback.takeover.audit_restored.push_back(a.index);
			}
		}

		bool restore_host_state()
		{
			if (engine.direct_match.enabled())
			{
				if (!engine.direct_match.restore_cursor(a.host.cursor) ||
					(side && !engine.direct_match.set_continuation(engine.generation, static_cast<pbd_replay_continuation>(side))))
					return refuse("direct_replay_cursor_restore_failed");
				// A round jump at or after the restored point has not happened in the timeline that runs again from it.
				if (engine.throw_break.restart && *engine.throw_break.restart >= a.index)
					engine.throw_break.restart.reset();
			}
			load_takeover_host(a.host);
			// These three values belong to the production checkpoint point inside the tick, after the entry preamble and
			// fight observation. The broader replay-control slot is intentionally earlier so it can undo the takeover action.
			engine.consumer_offset = entry.consumer_offset;
			engine.last_fight_index = entry.last_fight_index;
			engine.previous_held = entry.previous_held;
			engine.correction.render.marker_published = false;
			if (engine.correction.withhold_exact && engine.correction.replay_skip_draws)
			{
				if (const auto render = rsx::get_current_renderer(); render && render->ctrl)
				{
					const u32 slot = engine.pacing.marker_write.load(std::memory_order_acquire);
					// Only the anchor tick is re-executed before live rendering resumes, irrespective of rewind distance.
					engine.pacing.markers[slot % engine.pacing.markers.size()].store((u64{1} << 32) | render->ctrl->put.load(), std::memory_order_release);
					engine.pacing.marker_write.store(slot + 1, std::memory_order_release);
					engine.correction.withhold_flagged++;
					engine.correction.render.marker_slot = slot;
					engine.correction.render.marker_published = true;
				}
			}
			engine.battle_clock.tick = a.index;
			engine.battle_clock.frame_started = false;
			if (engine.battle_clock.enabled && engine.battle_clock.anchor_set)
			{
				const u64 logical = engine.battle_clock.anchor + (static_cast<u64>(a.index) + 1) * engine.battle_clock.freq / 60;
				if (!write_dword(game_address::frame_start_time, logical))
					return refuse("frame_start_write_failed");
			}

			return true;
		}

		bool rewind_record_writer()
		{
			const u32 request = playback.takeover.rewind_request.load(std::memory_order_relaxed) + 1;
			playback.takeover.rewind_to = a.index;
			playback.takeover.rewind_from = from;
			playback.takeover.rewind_pass = ++playback.takeover.restore_pass;
			playback.takeover.rewind_pages = static_cast<u32>(plan.size());
			playback.takeover.rewind_ns = restore_core_ns;
			playback.takeover.rewind_action.fill(0);
			std::strncpy(playback.takeover.rewind_action.data(), action, playback.takeover.rewind_action.size() - 1);
			if (engine.history.practice_continuous)
				engine.history.practice_rewind_prefix = engine.history.practice_anchor.prefix;
			engine.published.store(a.index, std::memory_order_release);
			playback.takeover.rewind_request.store(request, std::memory_order_release);
			if (!wait_until([&]
					{
						return playback.takeover.rewind_ack.load(std::memory_order_acquire) == request;
					}))
				return refuse("writer_rewind_timeout");

			return true;
		}

		bool discard_future_history()
		{
			// Correction keeps the window-start tick observation; only rows after the anchor are discarded.
			if (engine.history.practice_continuous)
			{
				if (!engine.history.practice_window.begin_branch() || !engine.history.practice_window.claim(a.index, a.index))
					return refuse("rolling_branch_refused");
				engine.sample_at(a.index) = {};
				engine.tick_at(a.index) = engine.history.practice_anchor.tick;
				engine.match_at(a.index) = engine.history.practice_anchor.match;
				engine.neutral_at(a.index) = engine.history.practice_anchor.neutral;
				engine.start_executed_at(a.index) = engine.history.practice_anchor.start;
				engine.history.practice_produced = engine.history.practice_anchor.prefix;
			}
			for (u32 t = a.index + 1; !engine.history.practice_continuous && t < from && t < engine.extent(); t++)
			{
				engine.sample_at(t) = {};
				engine.tick_at(t) = {};
				if (t < playback.replay.values.size())
					playback.replay.values[t] = 0;
			}

			return true;
		}

		void resume_input_capture()
		{
			engine.next_index = a.index + 1;
			engine.update_active = false;
			engine.battle_clock.frame_started = false;
			// A capture asked for at the boundary being left would describe a moment that no longer exists.
			playback.takeover.capture_pending = false;
			playback.rewind.capture_pending = false;
			if (!engine.fault.armed_all)
				engine.fault_arm_all();
			else
				engine.fault_rearm();
			playback.takeover.fault_armed = true;
			engine.undo.tick = a.index;
			engine.undo.ready = true;
			playback.takeover.ignore_pad_until_release = true;
			if (playback.replay.viewer_enabled)
				playback.replay.viewer.barrier(pbd_local_pad_word());
			if (practice.rewind)
				practice.restore_route_for_bridge(a.practice_route);
			playback.replay.paused = false;
			if (playback.replay.viewer_enabled)
				pbd::practice::native::frame_restore(a.frame_state);
			playback.replay.step = false;
			playback.replay.speed = 0;
			g_cfg.video.vblank_rate.set(playback.replay.fast.saved_vblank);
			engine.pacing.vblank_request.store(static_cast<u32>(playback.replay.fast.saved_vblank), std::memory_order_release);
			engine.pacing.player_rate.store(0, std::memory_order_release);
			pbd::player_volume::restore();
		}

		void start_restore_bridge()
		{
			// Resume through the correction path, so the remaining input-callback stages run as the replacement row and
			// the selected source goes live at T+1.
			auto& first = engine.sample_at(a.index);
			first = {};
			first.entry_seen = true;
			first.entry_r1 = ppu.gpr[1];
			first.before_read = true;
			first.before_counter = entry.counter;
			engine.reexecution.index = a.index;
			engine.reexecution.active = true;
			playback.takeover.bridge.active = true;
			playback.takeover.bridge.from = from;
			playback.takeover.bridge.side = side;
			playback.takeover.bridge.taken = a.host.replay_taken;
			playback.takeover.bridge.saved_correct = engine.correction.active;
			engine.correction.active = true;
			engine.correction.at = a.index + 1;
			engine.correction.depth = 1;
			engine.correction.all_known = true;
			engine.correction.phase = 1;
			engine.correction.clock.mismatches = 0;
			engine.correction.clock.replaying = false;
			engine.correction.begin = session_clock::now();
			engine.correction.render.restore_steady_ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
			engine.stage = 1;
			diagnostic_hooks::replay_timing(engine, true);
			g_pbd_replay_frame.store(true, std::memory_order_relaxed);
			engine.pacing.skip_draws.store(engine.correction.replay_skip_draws && !engine.correction.withhold_exact ? 1u : 0u, std::memory_order_relaxed);
			pbd::ordinary_metrics::rewind_frames(entry.counter);
			pbd::frame_presentation::flip_base.fetch_sub(from - a.index, std::memory_order_release);
			pbd::frame_presentation::mark_input(entry.counter);
			pbd::frame_presentation::mark_logical(entry.counter, a.segment, false, a.index);
			if (playback.replay.vblank)
				engine.pacing.grant();
		}
	};
} // namespace pbd::session_runtime
