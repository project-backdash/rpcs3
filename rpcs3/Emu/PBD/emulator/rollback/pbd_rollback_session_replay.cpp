// Replay controls at the boundary: pause, frame step, speed, the viewer's round and side choices and the controller
// taking a side.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/RSX/Overlays/overlay_message.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

u64 pbd::session_runtime::replay_steps::now_ms() noexcept
{
	return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

// Replay controls at the first dispatch of boundary index: read the controller, act on it, and hold
// here while paused or slowed.
replay_control_result pbd::session_runtime::boundary::replay_controls_at(u32 index)
{
	// Takeover. fighting: the update before this boundary was a fight step.
	const bool fighting_now = engine.session.in_match && index && engine.last_fight_index + 1 == index;
	replay_steps steps{*this, index, fighting_now};
	steps.prepare_control_boundary();
	steps.read_pad();
	if (engine.session.pending_end == guard_failed)
		return replay_control_result::stopped;
	if (playback.takeover.redispatch)
		return replay_control_result::restored;
	steps.take_requested_moment();
	if (diagnostic_hooks::scripted_replay_actions(steps))
		return replay_control_result::restored;
	if (engine.session.pending_end == guard_failed)
		return replay_control_result::stopped;
	// The takeover's clock begins only when the armed player presses a game input. One in control ends when its frames run out or
	// takeover_grace frames after the round's last fight frame (a K.O. or time out), before the round transition.
	if (steps.finish_takeover_action())
		return replay_control_result::restored;
	if (engine.session.pending_end == guard_failed)
		return replay_control_result::stopped;
	if (playback.replay.takeover && playback.takeover.phase == pbd::replay_takeover::phase::controlling && index >= playback.takeover.start &&
		(index - playback.takeover.start) % 60 == 0)
		steps.log_event("attempt", static_cast<s32>(playback.takeover.active_frames_left(index)));
	steps.publish();
	const auto release = steps.wait_control_release();
	if (release != replay_control_result::go)
		return release;
	if (playback.replay.step)
	{
		playback.replay.step = false;
		playback.replay.steps++;
		steps.log_event("step", 0);
	}
	steps.publish();
	playback.replay.last_release = session_clock::now();
	return replay_control_result::go;
}

void pbd::session_runtime::replay_steps::log_event(const char* kind, s32 value)
{
	const u32 remaining = playback.takeover.active_frames_left(index);
	const auto text = fmt::format("{\"type\":\"%s\",\"boundary\":%u,\"value\":%d,\"speed\":%d,\"paused\":%s,\"control\":%u,\"match\":%u,\"in_match\":%s,\"match_frame\":%u,\"takeover\":%u,\"frames_left\":%u,\"take_start\":%u,\"take_deadline\":%u,\"take_port\":%u,\"take_choice\":%u}\n",
		kind, index, value, playback.replay.speed, json_bool(playback.replay.paused), playback.replay.control_port, engine.session.matches,
		json_bool(engine.session.in_match), pbd::session_runtime::match_frame(engine, index), static_cast<u32>(playback.takeover.phase), remaining, playback.takeover.start, playback.takeover.deadline,
		playback.takeover.port, playback.takeover.choice);
	playback.replay.control_file.write(text.data(), text.size());
}

void pbd::session_runtime::replay_steps::apply_speed()
{
	const u32 rate = static_cast<u32>(playback.replay.fast.saved_vblank) << std::max(playback.replay.speed, 0);
	g_cfg.video.vblank_rate.set(rate);
	engine.pacing.vblank_request.store(rate, std::memory_order_release);
	engine.pacing.player_rate.store(playback.replay.speed > 0 ? rate : 0, std::memory_order_release);
	pbd::player_volume::apply(playback.replay.paused || playback.replay.speed != 0);
}

void pbd::session_runtime::replay_steps::set_pause(bool paused)
{
	if (paused == playback.replay.paused)
		return;
	playback.replay.paused = paused;
	apply_speed();
	log_event(paused ? "pause" : "resume", 0);
}

void pbd::session_runtime::replay_steps::set_speed(s32 speed)
{
	speed = std::clamp(speed, -2, 2);
	if (speed == playback.replay.speed)
		return;
	playback.replay.speed = speed;
	apply_speed();
	log_event("speed", speed);
}

void pbd::session_runtime::replay_steps::take(u32 port)
{
	if (port == playback.replay.control_port)
		return;
	if (engine.direct_match.enabled() &&
		(!engine.direct_match.begun() || (!playback.takeover.null_input && !engine.direct_match.set_continuation(engine.generation,
																			   static_cast<pbd_replay_continuation>(port)))))
	{
		log_event("take_refused", static_cast<s32>(port));
		return;
	}
	playback.replay.control_port = port;
	if (port)
	{
		playback.replay.taken = true;
		set_speed(0);
		set_pause(false);
	}
	log_event("take", static_cast<s32>(port));
}

void pbd::session_runtime::replay_steps::publish()
{
	if (playback.replay.viewer_enabled)
	{
		pbd::replay_viewer::snapshot view;
		view.enabled = 1;
		view.menu = static_cast<u32>(playback.replay.viewer.menu);
		view.choice = playback.replay.viewer.choice;
		view.paused = playback.replay.paused;
		view.speed = playback.replay.speed + 2;
		view.round = playback.replay.round;
		view.match = engine.session.matches;
		view.frame = pbd::session_runtime::match_frame(engine, index);
		view.takeover = playback.takeover.phase;
		view.take_choice = playback.takeover.choice;
		view.port = playback.takeover.port;
		view.frames_left = playback.takeover.visible_frames_left(index);
		view.flags = pbd::replay_viewer::display_flags(playback.replay.viewer, playback.replay.was_fighting);
		view.fast = playback.replay.fast.active;
		view.bookmarked = playback.replay.viewer_bookmarked;
		u32 counter = 0;
		const bool counter_valid = fighting_now && read_word(game_address::battle_counter, counter);
		pbd::practice::native::frame_boundary(counter, counter_valid);
		if (fighting_now)
			pbd::practice::native::frame_feedback(view.fighters);
		for (const auto& r : playback.replay.viewer_rounds)
			if (r.match == engine.session.matches && view.count < view.rounds.size())
				view.rounds[view.count++] = r.round;
		for (usz side = 0; side < 2; side++)
			view.history[side] = playback.replay.viewer_history[side].rows;
		// The score strip: the names the file recorded, and the set score the launcher kept beside it.
		if (engine.direct_match.enabled() && !engine.direct_match.live_inputs())
		{
			const auto& names = engine.direct_match.player_names();
			view.strip.left_name = names[0];
			view.strip.right_name = names[1];
			if (playback.replay.set)
			{
				view.strip.first_to = playback.replay.set->first_to;
				view.strip.left_score = playback.replay.set->left;
				view.strip.right_score = playback.replay.set->right;
			}
		}
		pbd::replay_viewer::presentation.store(view);
	}
	if (!engine.live_stats)
		return;
	const u32 frame = pbd::session_runtime::match_frame(engine, index);
	const bool fighting = playback.replay.was_fighting;
	engine.live_pub.replay(playback.replay.paused, playback.replay.speed, playback.replay.control_port, engine.session.in_match ? engine.session.matches : 0, frame,
		fighting ? playback.replay.round : 0, fighting ? index - playback.replay.round_start : 0);
	const u32 frames_left = playback.takeover.visible_frames_left(index);
	engine.live_pub.takeover(playback.replay.takeover, static_cast<u32>(playback.takeover.phase), playback.takeover.port, frames_left, playback.takeover.choice);
}

void pbd::session_runtime::replay_steps::start_takeover(u32 port)
{
	if (!port || port > 2 || (engine.direct_match.enabled() && !engine.direct_match.begun()))
	{
		log_event("take_refused", static_cast<s32>(port));
		rsx::overlays::queue_message(std::string("Take Control is available once the replay reaches the fight."), 3'000'000);
		return;
	}
	playback.replay.viewer_bookmarked = false;
	if (playback.replay.takeover_fast && (!playback.takeover.keyframe.valid || playback.takeover.keyframe.index != index))
		request_takeover_capture(index);
	playback.takeover.phase = pbd::replay_takeover::phase::controlling;
	playback.takeover.port = port;
	playback.takeover.start = index;
	playback.takeover.start_frame = pbd::session_runtime::match_frame(engine, index);
	playback.takeover.match = engine.session.matches;
	playback.takeover.deadline = index + playback.takeover.frames;
	take(port);
	set_speed(0);
	set_pause(false);
	log_event("takeover_start", static_cast<s32>(port));
}

void pbd::session_runtime::replay_steps::arm_takeover(u32 port)
{
	playback.takeover.phase = pbd::replay_takeover::phase::armed;
	playback.takeover.port = port;
	set_speed(0);
	set_pause(false);
	log_event("takeover_armed", static_cast<s32>(port));
}

void pbd::session_runtime::replay_steps::show_arm_prompt(u32 port, bool was_paused)
{
	playback.replay.step = false;
	playback.replay.test.resume_at = {};
	playback.replay.test.step_resume = false;
	playback.replay.test.steps = 0;
	playback.takeover.confirm_was_paused = was_paused;
	playback.takeover.phase = pbd::replay_takeover::phase::enable_prompt;
	playback.takeover.port = port;
	playback.takeover.choice = 0;
	set_pause(true);
	log_event("takeover_confirm", static_cast<s32>(port));
}

void pbd::session_runtime::replay_steps::cancel_arm_prompt()
{
	const bool was_paused = playback.takeover.confirm_was_paused;
	const u32 port = playback.takeover.port;
	playback.takeover.phase = pbd::replay_takeover::phase::watching;
	playback.takeover.port = 0;
	playback.takeover.choice = 0;
	set_pause(was_paused);
	log_event("takeover_cancel", static_cast<s32>(port));
	log_event("take", 0);
}

void pbd::session_runtime::replay_steps::show_prompt(u16 held)
{
	playback.takeover.phase = pbd::replay_takeover::phase::end_prompt;
	// Time-up owns this boundary until Retry/Return; a queued test resume or step cannot release it.
	playback.replay.step = false;
	playback.replay.test.resume_at = {};
	playback.replay.test.step_resume = false;
	playback.replay.test.steps = 0;
	if (playback.replay.viewer_enabled)
	{
		playback.replay.viewer.menu = pbd::replay_viewer::page::none;
		playback.replay.viewer.barrier(held);
		playback.replay.step = false;
		playback.replay.pad = 0;
	}
	playback.takeover.choice = 0;
	set_pause(true);
	log_event("takeover_prompt", static_cast<s32>(playback.takeover.port));
}

// Retry/Return attempts the pinned in-memory restore first. If it cannot restore, end this run with a takeover_jump
// row, so its host can reconstruct (match, frame) from the replay's start with that side taken (0 = none).
void pbd::session_runtime::replay_steps::jump(const char* action, u32 match_number, u32 frame, u32 side)
{
	if (engine.session.pending_end != collecting)
		return;
	if (!std::strcmp(action, "again") || !std::strcmp(action, "return"))
	{
		// Retry/Return discards automatic queues before restoring the earlier owner.
		playback.takeover.ignore_pad_until_release = true;
		playback.replay.test.resume_at = {};
		playback.replay.test.step_resume = false;
		playback.replay.test.steps = 0;
	}
	if (playback.replay.takeover_fast && (!std::strcmp(action, "again") || !std::strcmp(action, "return")))
	{
		if (restore_takeover(action, side, index))
			return;
		if (engine.session.pending_end == guard_failed)
			return;
		if (!engine.active.load())
			return;
		if (playback.replay.viewer_enabled)
		{
			rsx::overlays::queue_message(std::string("This moment can no longer be restored. Exit to Replays and open the replay again."), 5'000'000);
			log_event("return_refused", static_cast<s32>(frame));
		}
	}
	const auto text = fmt::format("{\"type\":\"takeover_jump\",\"action\":\"%s\",\"match\":%u,\"frame\":%u,\"side\":%u,\"boundary\":%u,\"seconds\":%u}\n",
		action, match_number, frame, side, index, playback.takeover.frames / 60);
	playback.replay.control_file.write(text.data(), text.size());
	engine.session.pending_end = takeover_relaunch;
	set_pause(false);
	pbd_session_log.warning("Replay: %s at boundary %u: the replay starts again at frame %u of match %u.", action, index, frame, match_number);
}

void pbd::session_runtime::replay_steps::try_again()
{
	jump("again", playback.takeover.match, playback.takeover.start_frame, playback.takeover.port);
}

void pbd::session_runtime::replay_steps::return_to_replay()
{
	jump("return", playback.takeover.match, playback.takeover.start_frame, 0);
}

// L1: the round before the one being fought (between rounds, the one just fought) from its "Round n" intro; before any
// round of this match, the match's start.
void pbd::session_runtime::replay_steps::previous_round()
{
	if (!engine.session.in_match)
		return;
	const u32 target = fighting_now ? (playback.replay.round > 1 ? playback.replay.round - 1 : 1) : std::max<u32>(playback.replay.round, 1);
	if (playback.rewind.enabled)
	{
		go_to_round(target);
		return;
	}
	u32 frame = 0;
	for (const auto& r : playback.takeover.rounds)
	{
		if (r[0] == engine.session.matches && r[1] == target && target > 1)
			frame = r[2] > 320 ? r[2] - 320 : 0;
	}
	jump("prev", engine.session.matches, frame, 0);
}

// R1: fast forward (muted) until the next round's first fight frame.
void pbd::session_runtime::replay_steps::next_round()
{
	if (!engine.session.in_match || playback.replay.fast.active)
		return;
	playback.takeover.next_round = playback.replay.round + 1;
	playback.takeover.next_match = engine.session.matches;
	playback.replay.speed = 0;
	set_pause(false);
	g_cfg.video.vblank_rate.set(playback.replay.fast.rate);
	engine.pacing.vblank_request.store(playback.replay.fast.rate, std::memory_order_release);
	pbd::player_volume::mute();
	playback.replay.fast.active = true;
	log_event("next_round", static_cast<s32>(playback.takeover.next_round));
}

#include "Emu/PBD/emulator/replay/pbd_replay_pad_steps.h"

// Watch consumes both controllers and the focused keyboard once. A taken fighter receives only its own controller.
void pbd::session_runtime::replay_steps::read_pad()
{
	constexpr auto buttons = pbd::replay_controls::playback_buttons;
	static_assert(buttons.start == session_start_bit && buttons.select == session_select_bit);
	// The in-game Settings menu holds this controller while it is open and until its buttons are released after it closes:
	// no replay control acts and a taken fighter receives a neutral word.
	const auto pads = pbd_replay_pad_words();
	const bool claimed = engine.game_overlay.claim || pbd::settings_menu::claimed();
	const u16 keys = claimed ? 0 : pbd::replay_controls::keyboard_word();
	const u16 pad = claimed ? 0 : playback.replay.test.pad_word.value_or(static_cast<u16>(pads[0] | pads[1] | keys));
	// The HUD button is D-pad Up alone: the word above folds the left stick into the directions.
	const u16 dpad = claimed ? 0 : playback.replay.test.pad_word.value_or(static_cast<u16>(pbd_replay_dpad_word() | keys));
	playback.replay.hud = (dpad & pbd::replay_controls::hud_button) != 0;
	const auto pressed = static_cast<u16>(pad & ~playback.replay.pad_prev);
	// Every replay with the viewer, old or new, direct or session, runs the viewer's controls while
	// watching, in control and at the prompts. The bindings guarded by !viewer are those of a replay without the viewer.
	const bool viewer = playback.replay.viewer_enabled;
	replay_pad_steps{*this, pads, pad, pressed, viewer}.run();
}
