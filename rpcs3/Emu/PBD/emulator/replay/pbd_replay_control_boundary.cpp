#include "stdafx.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/RSX/Utils/rsx_utils.h"
#include "Emu/RSX/Overlays/overlay_message.h"

using namespace pbd::session_runtime;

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
	auto& take = playback.takeover;
	if (!take.auto_start)
		return;
	using phase = pbd::replay_takeover::phase;
	if (take.phase == phase::armed && engine.session.in_match && !fighting_now)
		return;
	take.auto_start = false;
	if (take.phase != phase::armed)
		return;
	// A match can end during the intro. Do not carry a pending side into the next match.
	const u32 port = std::exchange(take.port, 0);
	take.phase = phase::watching;
	if (engine.session.in_match)
		start_takeover(port);
}

replay_control_result pbd::session_runtime::replay_steps::wait_control_release()
{
	for (;;)
	{
		// Paused: held until resumed, one frame is stepped, the player leaves or stops, or the emulation stops.
		for (u32 polls = 0; playback.replay.paused && !playback.replay.step && engine.session.pending_end == collecting; polls++)
		{
			if (polls % 3 == 0)
				rsx::set_native_ui_flip(); // menu response within one frame while paused
			if (polls && polls % 400 == 0)
				log_event("paused", static_cast<s32>(polls / 200));
			if (engine.stop_file.written())
			{
				engine.session.pending_end = user_stopped;
				break;
			}
			if (pbd_emulation_stopping(ppu))
				return replay_control_result::stopped;
			if (diagnostic_hooks::scripted_replay_release(*this, polls))
				break;
			sleep_unlocked(ppu, std::chrono::milliseconds(5));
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
			if (pbd_emulation_stopping(ppu))
				return replay_control_result::stopped;
			sleep_unlocked(ppu, std::chrono::milliseconds(2));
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
