// Replay controls at the boundary: pause, frame step, speed, the viewer's round and side choices and the controller
// taking a side.
#include "stdafx.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/session/pbd_leave_request.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/RSX/Utils/rsx_utils.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/RSX/Overlays/overlay_message.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

using namespace pbd::session_runtime;

namespace
{
	void publish_fast_forward(u32 match)
	{
		auto view = pbd::replay_viewer::presentation.load();
		view.enabled = 1;
		view.fast = 1;
		view.menu = 0;
		view.takeover = pbd::replay_takeover::phase::watching;
		view.fighting = view.frame_panel = false;
		view.history_shown = {};
		view.match = match;
		pbd::replay_viewer::presentation.store(view);
	}

	void write_round(auto& file, u32 match_number, u32 round, u32 match_frame, u32 index)
	{
		file.write_row([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "round")
			        .integer("match", match_number)
			        .integer("round", round)
			        .integer("match_frame", match_frame)
			        .integer("boundary", index)
			        .line();
			});
	}
} // namespace

bool pbd::session_runtime::replay_session::leave_held(std::span<const u16> pads, session_clock::time_point now)
{
	return leave_asked(engine.session, engine.shown_stats(), playback.replay.leave, pads, now);
}

replay_control_result pbd::session_runtime::replay_session::apply_controls(u32 index)
{
	if (playback.replay.takeover_fast)
		save_takeover_host();
	if (playback.rewind.enabled)
		playback.rewind.dispatch_host = playback.takeover.dispatch_slot;
	const bool fighting = engine.session.in_match && index && engine.carried.last_fight_index + 1 == index;
	const bool round_start = update_replay_round(index, fighting);
	playback.replay.was_fighting = fighting;
	rewind_schedule(index, fighting, round_start);
	replay_control_result result;
	if (playback.replay.fast.active)
	{
		publish_fast_forward(engine.session.matches);
		// Hold this dispatch without applying the normal pause speed or replacing the seek target.
		for (u32 polls = 0; pbd::settings_menu::claimed() && engine.session.pending_end == collecting; ++polls)
		{
			if (engine.stop_file.written())
			{
				engine.session.pending_end = user_stopped;
				break;
			}
			if (pbd_emulation_stopping(ppu))
				return replay_control_result::stopped;
			if (polls % 3 == 0)
				rsx::set_native_ui_flip();
			sleep_unlocked(ppu, std::chrono::milliseconds(5));
		}
		replay_steps steps{*this, index, fighting};
		result = steps.fast_controls() ? replay_control_result::restored : replay_control_result::go;
	}
	else
		result = replay_controls_at(index);
	if (result == replay_control_result::restored)
		playback.takeover.redispatch = false;
	return result;
}

bool pbd::session_runtime::replay_session::update_replay_round(u32 index, bool fighting)
{
	bool round_start = false;
	const u32 recorded_round = engine.direct_match.recorded_round(index);
	// The latest recorded initializer can still be the preceding round's. The viewer's round
	// travels with a rewind checkpoint, so a stale marker must not move it backwards.
	if (engine.session.in_match && recorded_round)
		playback.replay.round = std::max(playback.replay.round, recorded_round);
	if (!engine.session.in_match)
		playback.replay.round = 0;
	else if (fighting && !playback.replay.was_fighting)
	{
		round_start = true;
		if (!recorded_round)
			playback.replay.round++;
		else if (playback.replay.round < 32 && !engine.direct_match.round_frame(playback.replay.round + 1))
		{
			// A gap in fight steps alone need not mean a new round. Check the zero-based ordinal
			// at the fight without inventing a recorded initializer or changing any guest word.
			u32 ordinal = 0;
			if (read_word(game_address::round_ordinal, ordinal) && ordinal == playback.replay.round)
				++playback.replay.round;
		}
		const u32 frame = pbd::session_runtime::match_frame(engine, index);
		pbd::try_optional([&]
			{
				pbd::replay_viewer::observe_round(playback.replay.viewer_rounds, engine.session.matches, playback.replay.round, frame);
			});
		write_round(playback.replay.control_file, engine.session.matches, playback.replay.round, frame, index);
		if (playback.replay.takeover_fast && playback.takeover.phase == pbd::replay_takeover::phase::watching)
			request_takeover_capture(index);
		const auto& fast = playback.replay.fast;
		if (pbd::replay_viewer::round_forward_finished(fast.to_match, fast.to_round,
				engine.session.matches, engine.session.in_match, playback.replay.round, true))
			end_replay_fast(engine.pacing, playback, index, engine.session.matches);
	}

	return round_start;
}

void pbd::session_runtime::replay_session::finish_fast_playback(u32 index)
{
	const auto& fast = playback.replay.fast;
	if (!fast.active || !fast.to_match)
		return;
	const auto& session = engine.session;
	const bool arrived = fast.to_round ?
	                         pbd::replay_viewer::round_forward_finished(fast.to_match, fast.to_round, session.matches, session.in_match, playback.replay.round, playback.replay.was_fighting) :
	                         pbd::replay_viewer::seek_finished(fast.to_match, fast.to_frame, session.matches, session.in_match, pbd::session_runtime::match_frame(engine, index));
	if (arrived)
		end_replay_fast(engine.pacing, playback, index, engine.session.matches);
}

// Replay controls at the first dispatch of boundary index: read the controller, act on it, and hold
// here while paused or slowed.
replay_control_result pbd::session_runtime::replay_session::replay_controls_at(u32 index)
{
	// Takeover. fighting: the update before this boundary was a fight step.
	const bool fighting_now = engine.session.in_match && index && engine.carried.last_fight_index + 1 == index;
	replay_steps steps{*this, index, fighting_now};
	steps.prepare_control_boundary();
	steps.read_pad();
	if (engine.session.pending_end == guard_failed)
		return replay_control_result::stopped;
	if (playback.takeover.redispatch)
		return replay_control_result::restored;
	if (diagnostic_hooks::scripted_replay_actions(steps))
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
	playback.replay.control_file.write_row([&]
		{
			return pbd::json::object_writer{}
		        .string("type", kind)
		        .integer("boundary", index)
		        .integer("value", value)
		        .integer("speed", playback.replay.speed)
		        .boolean("paused", playback.replay.paused)
		        .integer("control", playback.replay.control_port)
		        .integer("match", engine.session.matches)
		        .boolean("in_match", engine.session.in_match)
		        .integer("match_frame", pbd::session_runtime::match_frame(engine, index))
		        .integer("takeover", static_cast<u32>(playback.takeover.phase))
		        .integer("frames_left", remaining)
		        .integer("take_start", playback.takeover.start)
		        .integer("take_deadline", playback.takeover.deadline)
		        .integer("take_port", playback.takeover.port)
		        .integer("take_choice", playback.takeover.choice)
		        .line();
		});
}

// The pace of the chosen speed. Slow motion and frame steps hold the boundary instead, so they run at the player's rate.
void pbd::session_runtime::replay_session::apply_speed()
{
	const u32 rate = pbd::host_pace::player(engine.pacing) << std::max(playback.replay.speed, 0);
	pbd::host_pace::run_at(engine.pacing, rate);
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

bool pbd::session_runtime::replay_steps::take(u32 port, bool await_anchor)
{
	if (port == playback.replay.control_port)
		return true;
	if (engine.direct_match.enabled() && (!engine.direct_match.begun() ||
			(!playback.takeover.null_input && !(await_anchor ? engine.direct_match.can_take(engine.generation)
				: engine.direct_match.set_continuation(engine.generation, static_cast<pbd::replay_continuation>(port))))))
	{
		log_event("take_refused", static_cast<s32>(port));
		return false;
	}
	playback.replay.control_port = port;
	if (port)
	{
		playback.replay.taken = true;
		set_speed(0);
		set_pause(false);
	}
	log_event("take", static_cast<s32>(port));
	return true;
}

void pbd::session_runtime::replay_steps::publish()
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
	view.fighting = playback.replay.was_fighting;
	view.frame_panel = playback.replay.viewer.frame_panel;
	view.history_shown = playback.replay.viewer.history_sides;
	view.fast = playback.replay.fast.active;
	view.bookmarked = playback.replay.viewer_bookmarked;
	u32 counter = 0;
	const bool counter_valid = fighting_now && read_word(game_address::battle_counter, counter);
	pbd::practice::native::frame_boundary(counter, counter_valid);
	if (fighting_now)
		pbd::practice::native::frame_feedback(view.fighters);
	for (const auto& r : pbd::replay_viewer::visible_rounds(playback.replay.viewer_rounds, engine.session.matches))
		if (view.count < view.rounds.size())
			view.rounds[view.count++] = r.round;
	for (usz side = 0; side < 2; side++)
		view.history[side] = playback.replay.viewer_history[side].rows;
	// The score strip: the names the file recorded, and the set score the launcher kept beside it.
	if (engine.direct_match.enabled() && !engine.direct_match.live_inputs())
	{
		const auto& names = engine.direct_match.player_names();
		if (!pbd::try_optional([&]
				{
					view.strip.left_name = names[0];
					view.strip.right_name = names[1];
				}))
			view.strip = {};
		if (playback.replay.set)
		{
			view.strip.first_to = playback.replay.set->first_to;
			view.strip.left_score = playback.replay.set->left;
			view.strip.right_score = playback.replay.set->right;
		}
	}
	pbd::replay_viewer::presentation.store(view);
}

void pbd::session_runtime::replay_steps::start_takeover(u32 port)
{
	if (!port || port > 2 || (engine.direct_match.enabled() && !engine.direct_match.begun()))
	{
		log_event("take_refused", static_cast<s32>(port));
		rsx::overlays::queue_message(std::string("Take Control is available once the replay reaches the fight."), 3'000'000);
		return;
	}
	// Capture the cursor before changing sides. A refused handoff must leave the viewer and any round capture alone.
	const bool pending = playback.takeover.capture_pending && playback.takeover.capture_index == index;
	if (!pending && playback.replay.takeover_fast && (!playback.takeover.keyframe.checkpoint.valid || playback.takeover.keyframe.index != index))
		request_takeover_capture(index);
	if (!take(port, playback.takeover.capture_pending && !practice.enabled))
	{
		playback.takeover.capture_pending = pending;
		return;
	}
	playback.replay.viewer_bookmarked = pbd::replay_viewer::bookmark_state::none;
	playback.takeover.phase = pbd::replay_takeover::phase::controlling;
	playback.takeover.port = port;
	playback.takeover.first_word = 0;
	playback.takeover.start = index;
	playback.takeover.start_frame = pbd::session_runtime::match_frame(engine, index);
	playback.takeover.match = engine.session.matches;
	playback.takeover.deadline = index + playback.takeover.frames;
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

void pbd::session_runtime::replay_steps::show_prompt(u16 held)
{
	playback.takeover.phase = pbd::replay_takeover::phase::end_prompt;
	// Time-up owns this boundary until Retry/Return; a queued step cannot release it.
	playback.replay.step = false;
	diagnostic_hooks::forget_scripted_release(engine);
	playback.replay.viewer.menu = pbd::replay_viewer::page::none;
	playback.replay.viewer.barrier(held);
	playback.replay.pad = 0;
	playback.takeover.choice = 0;
	set_pause(true);
	log_event("takeover_prompt", static_cast<s32>(playback.takeover.port));
}

// Retry/Return restores the pinned moment from memory. A refusal before the first write has changed nothing, so the
// replay goes on from where it is: the taken side plays or its prompt stands, and only the message differs.
void pbd::session_runtime::replay_steps::end_take(pbd::replay_takeover::action action, u32 side)
{
	if (engine.session.pending_end != collecting)
		return;
	const bool awaited_release = playback.takeover.ignore_pad_until_release;
	playback.takeover.ignore_pad_until_release = true;
	diagnostic_hooks::forget_scripted_release(engine);
	if (restore_takeover(action, static_cast<pbd::replay_takeover::owner>(side), index))
		return;
	if (engine.session.pending_end == guard_failed || !engine.active.load())
		return;
	// The prompt and the moment are untouched: the viewer chooses again or leaves. In a fight the held buttons stay kept
	// from the taken fighter, who would attack with them.
	playback.takeover.ignore_pad_until_release = awaited_release || playback.takeover.phase == pbd::replay_takeover::phase::controlling;
	if (pbd::replay_takeover::may_pass(playback.takeover.refusal))
	{
		rsx::overlays::queue_message(std::string("Could not go back just yet. Try again."), 5'000'000);
		return;
	}
	rsx::overlays::queue_message(std::string("This moment can no longer be restored. Exit to Replays and open the replay again."), 5'000'000);
	log_event("return_refused", static_cast<s32>(playback.takeover.start_frame));
	pbd_session_log.warning("Replay: frame %u of match %u cannot be restored at boundary %u (%s).", playback.takeover.start_frame,
		playback.takeover.match, index, name(action));
}

void pbd::session_runtime::replay_steps::try_again()
{
	end_take(pbd::replay_takeover::action::again, playback.takeover.port);
}

void pbd::session_runtime::replay_steps::return_to_replay()
{
	end_take(pbd::replay_takeover::action::back, 0);
}

replay_steps::control_input pbd::session_runtime::replay_steps::read_controls() const
{
	return read_controls(pbd_replay_pad_words());
}

replay_steps::control_input pbd::session_runtime::replay_steps::read_controls(std::array<u16, 2> pads) const
{
	// Only live controls pass through Settings. Recorded fighter inputs never do.
	if (engine.game_overlay.claim || pbd::settings_menu::claimed())
		return {};
	const u16 closing = pbd::settings_menu::closing_buttons();
	for (auto& pad : pads)
		pad &= ~closing;
	control_input input{pads};
	const u16 keys = pbd::replay_controls::keyboard_word();
	const u16 live = static_cast<u16>(input.pads[0] | input.pads[1] | keys);
	input.word = diagnostic_hooks::scripted_pad(engine, live);
	input.keys = input.word == live ? keys : input.word;
	// The HUD button is D-pad Up alone: the word above folds the left stick into the directions.
	const u16 dpad = diagnostic_hooks::scripted_pad(engine, static_cast<u16>((pbd_replay_dpad_word() & ~closing) | keys));
	input.hud = (dpad & pbd::replay_controls::hud_button) != 0;
	return input;
}

// The controls act on both controllers and the keyboard; a taken fighter receives only its own controller.
void pbd::session_runtime::replay_steps::read_pad()
{
	const auto input = read_controls();
	playback.replay.hud = input.hud;
	act_on_pad(input.pads, input.word, input.keys);
}

void pbd::session_runtime::replay_steps::act_on_pad(const std::array<u16, 2>& pads, u16 pad, u16 keys)
{
	settings_pause();
	// While the press that acted is held, the controller gives the game a neutral word; releasing every button ends it.
	if (playback.takeover.ignore_pad_until_release)
	{
		playback.replay.viewer.barrier(pad);
		if (!pad)
			playback.takeover.ignore_pad_until_release = false;
	}
	// Expiry owns this boundary before a Retry/Return/Start word can dispatch or restore.
	// This also runs on paused/slowed polls; no game sample or step at the expired index can escape.
	if (playback.replay.takeover && pbd::replay_viewer::takeover_prompt_due(playback.takeover.phase, index,
										playback.takeover.deadline, fighting_now, engine.carried.last_fight_index, playback.takeover.start))
		show_prompt(pad);
	viewer_action(pad);
	// The taken fighter reads the player's own controller: the public Watch keeps it on port 2 whichever side is taken.
	if (playback.replay.control_port)
		playback.replay.pad = pbd::controllers::settings::remap_attacks(pbd::replay_controls::taken_word(playback.replay.pad, pads,
			pbd::replay_controls::taken_input_port(playback.replay.control_port, playback.replay.input_port)));
	// Two viewers each holding one of the buttons do not leave.
	if (leave_held(std::array{pads[0], pads[1], keys}))
	{
		log_event("leave", 0);
		pbd_session_log.warning("Replay: START + SELECT held at boundary %u: the player leaves the replay.", index);
	}
}
