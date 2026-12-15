// run()'s later steps: the exit gate, the replay controls and the row completion.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"

bool pbd::session_runtime::boundary::exit_gate(u32 index)
{
	if (engine.session.enabled && engine.session.gate.enabled && match.peer.enabled && pc == pcs[0] && !engine.update_active && !engine.reexecution.active)
	{
		bool hold = false;
		if (engine.session.gate.seg && engine.session.gate.seg == engine.session.segments.number)
		{
			const u32 s = engine.session.gate.seg, b = index, lag = engine.session.gate.lag;
			if (!engine.session.gate.ready)
				engine.session.gate.ready = pbd::fn_hook::gate_ready_tick.load();
			engine.session.gate.through = b; // every test of an index below b has run (the handler of tick b runs after this boundary)

			if (!(engine.session.gate.ready && engine.session.gate.ready - 1 + lag <= b))
				hold = true;
			else
			{
				// Open at b only if the other peer was ready at b - lag too. Undecided while its first ready index is unknown and its tests are
				// not yet recorded through b - lag (with lockstep menus and lag > input delay this does not wait in practice).

				if (!engine.session.gate.opened && exit_gate_hold_expired(s, b))
					return true;
				if (wait_exit_gate(s, b, lag))
					return true;
				const u32 r = engine.session.gate.peer_ready_seg[s % 8] == s ? engine.session.gate.peer_ready[s % 8] : 0u;
				// Widened: the other PC's index near the top of its range must not wrap into an early open on this PC alone.
				hold = !(r && u64{r} - 1 + lag <= b);
				if (!hold && !engine.session.gate.opened)
				{
					engine.session.gate.opened = true;
					const auto text = fmt::format("{\"type\":\"session_gate\",\"segment\":%u,\"scene\":%u,\"local_ready\":%u,\"remote_ready\":%u,\"open\":%u,\"lag\":%u}\n",
						s, engine.session.segments.scene, engine.session.gate.ready - 1, r - 1, b, lag);
					match.peer.file.write(text.data(), text.size());
				}
			}
		}
		pbd::fn_hook::gate_hold.store(hold ? 1u : 0u);
	}
	return false;
}

bool pbd::session_runtime::boundary::apply_replay_controls(u32 index)
{
	// Replay controls: pause, frame step, speed and the controller taking a side, before this boundary's inputs are chosen.
	if (playback.replay.controls && !engine.update_active && !engine.reexecution.active && pc == pcs[0])
	{
		if (playback.replay.takeover_fast)
			save_takeover_host();
		if (playback.rewind.enabled)
			playback.rewind.dispatch_host = playback.takeover.dispatch_slot;
		const bool fighting = engine.session.in_match && index && engine.last_fight_index + 1 == index;
		const bool round_start = update_replay_round(index, fighting);
		playback.replay.was_fighting = fighting;
		rewind_schedule(index, fighting, round_start);
		if (playback.replay.fast.active)
		{
			if (engine.live_stats)
				engine.live_pub.replay(false, 2, 0, 0, 0);
			if (playback.replay.viewer_enabled)
			{
				auto view = pbd::replay_viewer::presentation.load();
				view.enabled = 1;
				view.fast = 1;
				view.menu = 0;
				view.takeover = pbd::replay_takeover::phase::watching;
				view.flags = 0;
				view.match = engine.session.matches;
				pbd::replay_viewer::presentation.store(view);
				// The in-game Settings menu holds this controller here too, so a hold made in the menu never leaves the replay.
				const u16 pad = pbd::settings_menu::claimed() ? 0 : pbd_local_pad_word();
				const bool leaving = (pad & (session_select_bit | session_start_bit)) == (session_select_bit | session_start_bit);
				const auto now = session_clock::now();
				if (leaving && !playback.replay.leave_held)
					playback.replay.leave_from = now;
				playback.replay.leave_held = leaving;
				const u32 hold_ms = leaving ? static_cast<u32>(std::chrono::duration_cast<std::chrono::milliseconds>(now - playback.replay.leave_from).count()) : 0;
				if (engine.live_stats)
					engine.live_pub.leave(leaving, std::min(hold_ms, pbd::live_stats::leave_hold_total_ms));
				if (hold_ms >= pbd::live_stats::leave_hold_total_ms)
					engine.session.pending_end = user_stopped;
				// A running seek keeps reading Left / Right, so the newest target wins and holding either keeps going.
				if (playback.rewind.seeking && engine.session.pending_end == collecting)
				{
					replay_steps steps{*this, index, fighting};
					if (steps.seek_poll())
					{
						playback.takeover.redispatch = false;
						engine.end_callback();
						return true;
					}
				}
			}
		}
		else
		{
			const auto result = replay_controls_at(index);
			if (result == replay_control_result::restored)
			{
				playback.takeover.redispatch = false;
				engine.end_callback();
				return true;
			}
			if (result == replay_control_result::stopped)
			{
				if (engine.session.pending_end != guard_failed)
					pbd_session_log.warning("Emulation stopped while the replay was held at boundary %u.", index);
				finish(engine.session.pending_end == guard_failed ? guard_failed : emulation_stopped);
				engine.end_callback();
				return true;
			}
		}
		if (engine.session.pending_end == guard_failed)
		{
			finish(guard_failed);
			engine.end_callback();
			return true;
		}
	}
	return false;
}

void pbd::session_runtime::boundary::complete_row(u32 index, update_sample& row)
{
	if (row.completed || row.failure)
	{
		engine.update_active = false;
		if (engine.reexecution.active && engine.correction.active)
		{
			complete_corrected_row(row);
		}
		else if (engine.reexecution.active)
		{
			// A diagnostic repeat of one tick, compared with its first execution and never published.
			diagnostic_hooks::compare_repeat(engine, row);
			engine.reexecution.active = false;
			engine.pacing.skip_draws.store(0u, std::memory_order_relaxed);
		}

		else
		{
			complete_live_row(index, row);
		}
	}
}
