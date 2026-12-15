#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/RSX/Overlays/overlay_message.h"

void pbd::session_runtime::replay_steps::prepare_control_boundary()
{
	// A seek has arrived (its fast forward ended, or the restore landed on the moment): pause there if the replay was paused.
	if (playback.rewind.seeking && !playback.replay.fast.active)
	{
		playback.rewind.seeking = false;
		if (std::exchange(playback.rewind.pause_after, false))
			set_pause(true);
		log_event("seek_done", static_cast<s32>(pbd::session_runtime::match_frame(engine, index)));
	}
	// Take Control asked for before the fight starts on its first fight boundary.
	if (playback.takeover.auto_start && (playback.takeover.phase != pbd::replay_takeover::phase::armed || !engine.session.in_match))
		playback.takeover.auto_start = false;
	else if (playback.takeover.auto_start && fighting_now)
	{
		playback.takeover.auto_start = false;
		start_takeover(playback.takeover.port);
	}
}

void pbd::session_runtime::replay_steps::take_requested_moment()
{
	// Trying a moment again: paused there with that side handed over; START plays. With the takeover it
	// is a timed takeover from this frame (Try again, SELECT + CROSS).
	if (playback.replay.take.match && !playback.replay.take.done && engine.session.in_match && engine.session.matches == playback.replay.take.match &&
		pbd::session_runtime::match_frame(engine, index) >= playback.replay.take.frame)
	{
		playback.replay.take.done = true;
		if (playback.takeover.timed_take)
		{
			playback.takeover.null_input = false;
			start_takeover(playback.replay.take.port);
		}
		else
			take(playback.replay.take.port);
		set_pause(true);
		if (playback.replay.take.resume_ms)
			playback.replay.test.resume_at = session_clock::now() + std::chrono::milliseconds(playback.replay.take.resume_ms);
	}
}

bool pbd::session_runtime::replay_steps::finish_takeover_action()
{
	if (playback.replay.takeover)
	{
		// Viewer expiry already ran before host dispatch in read_pad. Preserve legacy non-viewer ordering.
		if (playback.takeover.phase == pbd::replay_takeover::phase::controlling && !playback.replay.viewer_enabled && !playback.replay.paused &&
			pbd::replay_viewer::takeover_finished(index, playback.takeover.deadline, fighting_now, engine.last_fight_index, playback.takeover.start))
			show_prompt();
		if (playback.takeover.phase == pbd::replay_takeover::phase::end_prompt && playback.replay.test.choice_pending)
		{
			const u32 choice = std::exchange(playback.replay.test.choice_pending, 0u);
			if (choice == 1)
				try_again();
			else
				return_to_replay();
		}
		// A scripted answer queued before the timed prompt can restore here; leave the old callback dispatch, as
		// continuing would run against the pre-restore pc.
		if (playback.takeover.redispatch)
			return true;
	}
	return false;
}

replay_control_result pbd::session_runtime::replay_steps::wait_control_release()
{
	bool held = false;
	const auto hold = [&]()
	{
		if (held)
			return;
		held = true;
		vm::temporary_unlock(ppu);
	};
	for (;;)
	{
		// Paused: held until resumed, one frame is stepped, the player leaves or stops, or the emulation stops.
		for (u32 polls = 0; playback.replay.paused && !playback.replay.step && engine.session.pending_end == collecting; polls++)
		{
			hold();
			if (polls % (playback.replay.viewer_enabled ? 3 : 20) == 0)
				rsx::set_native_ui_flip(); // menu response within one frame while paused
			if (polls && polls % 400 == 0)
				log_event("paused", static_cast<s32>(polls / 200));
			if (!engine.stop_file.empty() && polls % 200 == 0 && fs::is_file(engine.stop_file))
			{
				engine.session.pending_end = user_stopped;
				break;
			}
			if (pbd_emulation_stopping(ppu))
				return replay_control_result::stopped;
			if (playback.takeover.phase != pbd::replay_takeover::phase::end_prompt && playback.takeover.phase != pbd::replay_takeover::phase::enable_prompt && playback.replay.test.resume_at != session_clock::time_point{} && session_clock::now() >= playback.replay.test.resume_at)
			{
				playback.replay.test.resume_at = {};
				set_pause(false);
				break;
			}
			if (playback.takeover.phase != pbd::replay_takeover::phase::end_prompt && playback.takeover.phase != pbd::replay_takeover::phase::enable_prompt && playback.replay.test.step_resume && polls % 10 == 9)
			{
				if (playback.replay.test.steps)
				{
					playback.replay.test.steps--;
					playback.replay.step = true;
					break;
				}
				playback.replay.test.step_resume = false;
				set_pause(false);
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
			read_pad();
			if (engine.session.pending_end == guard_failed)
				return replay_control_result::stopped;
			if (playback.takeover.redispatch)
				return replay_control_result::restored;
			publish();
		}
		if (playback.replay.step || playback.replay.paused || engine.session.pending_end != collecting || playback.replay.speed >= 0)
			break;
		// Slowed: held until this boundary is due (2 or 4 frame periods after the previous one, less a margin for the vblank wait).
		const auto due = playback.replay.last_release + std::chrono::microseconds((frame_period_us << -playback.replay.speed) - 4000);
		while (session_clock::now() < due && !playback.replay.paused && playback.replay.speed < 0 && engine.session.pending_end == collecting)
		{
			hold();
			if (pbd_emulation_stopping(ppu))
				return replay_control_result::stopped;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			read_pad();
			if (engine.session.pending_end == guard_failed)
				return replay_control_result::stopped;
			if (playback.takeover.redispatch)
				return replay_control_result::restored;
			publish();
		}
		if (!playback.replay.paused)
			break;
	}

	return replay_control_result::go;
}
