#include "stdafx.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/RSX/Overlays/overlay_message.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include <fstream>

void pbd::session_runtime::replay_steps::viewer_action(u16 pad)
{
	read_bookmark_reply();
	if (engine.session.in_match && engine.direct_match.enabled() && !engine.direct_match.live_inputs())
		pbd::replay_viewer::include_recorded_rounds(playback.replay.viewer_rounds, engine.session.matches,
			[&](u32 round)
			{
				return engine.direct_match.round_frame(round);
			});
	// Between rounds, focus the last round fought in this match.
	u32 round_count = 0, round_focus = 0;
	for (const auto& r : playback.replay.viewer_rounds)
	{
		if (r.match == engine.session.matches)
		{
			if (r.round <= std::max<u32>(playback.replay.round, 1))
				round_focus = round_count;
			++round_count;
		}
	}
	const pbd::replay_viewer::context context{playback.replay.paused, engine.session.in_match, playback.replay.speed, playback.takeover.phase,
		round_count, fighting_now, pbd::steady_ms(), round_focus, pbd::controllers::settings::clicks_with_actions(), playback.replay.hud};
	const auto pointer = pbd::replay_viewer::pointer_ui.take(playback.replay.viewer.menu, playback.takeover.phase, engine.session.matches);
	// A click owns this host word before a mapped mouse button could start a taken fighter or confirm a new prompt.
	const auto action = pointer == pbd::replay_viewer::pointer_none ? playback.replay.viewer.poll(pad, context) :
	                                                                  playback.replay.viewer.pointer(pointer, context, pad);
	if (pointer != pbd::replay_viewer::pointer_none)
		playback.replay.viewer.barrier(pad);
	playback.replay.pad = action.game; // Only the returned game word can reach the taken fighter.
	playback.replay.pad_prev = pad;
	using command = pbd::replay_viewer::command;
	if (action.resume && playback.replay.paused)
		set_pause(false);
	switch (action.kind)
	{
	case command::exit:
		engine.session.pending_end = user_stopped;
		set_pause(false);
		log_event("exit_menu", 0);
		break;
	case command::leave:
		// Return to Launcher / Exit Game: asked of the launcher through the game window's pause menu, which ends this run as it
		// does for its own rows. Where the launcher cannot be asked that way, the replay ends as the hold-to-leave chord ends it.
		if (pbd::settings_menu::request_leave(action.value == 2 ? pbd::settings_menu::entry::quit : pbd::settings_menu::entry::launcher))
		{
			log_event("leave_menu", action.value);
			break;
		}
		engine.session.pending_end = user_stopped;
		set_pause(false);
		log_event("exit_menu", action.value);
		break;
	case command::pause: set_pause(!playback.replay.paused); break;
	case command::step:
		set_pause(true);
		playback.replay.step = true;
		break;
	case command::speed: set_speed(action.value); break;
	case command::step_back: seek_by(-1); break;
	case command::seek_back: seek_by(-static_cast<s32>(pbd::replay_rewind::step_frames)); break;
	case command::seek_forward: seek_by(static_cast<s32>(pbd::replay_rewind::step_frames)); break;
	case command::previous_round: go_to_round(pbd::replay_viewer::previous_round_target(playback.replay.round, fighting_now)); break;
	case command::next_round: go_to_round(playback.replay.round + 1); break;
	case command::round:
	{
		if (action.value < 0)
			break;
		u32 index = 0;
		for (const auto& r : playback.replay.viewer_rounds)
		{
			if (r.match == engine.session.matches && index++ == static_cast<u32>(action.value))
			{
				go_to_round(r.round);
				break;
			}
		}
		break;
	}
	case command::take_over: take_over(static_cast<u32>(action.value)); break;
	case command::start_take: start_takeover(playback.takeover.port); break;
	case command::retry: try_again(); break;
	case command::return_replay: return_to_replay(); break;
	case command::bookmark: bookmark_situation(); break;
	// The view changes drawing only: no pause, speed, take, menu or replay tick depends on it.
	case command::cycle_view: pbd::watch_view::cycle(); break;
	case command::full_view: pbd::watch_view::show_all(); break;
	case command::none: break;
	}
	playback.takeover.choice = playback.replay.viewer.take_choice;
}

// Whether the launcher has saved the bookmark it was asked for. Opening its reply takes time on the game's thread, so it
// is looked for ten times a second.
void pbd::session_runtime::replay_steps::read_bookmark_reply()
{
	using pbd::replay_viewer::bookmark_state;
	auto& replay = playback.replay;
	const auto now = pbd::steady_ms();
	if (replay.viewer_bookmarked != bookmark_state::saving || now < replay.bookmark_next_look)
		return;
	replay.bookmark_next_look = now + 100;
	std::ifstream reply(replay.bookmark_reply, std::ios::binary);
	std::array<char, 257> bytes{};
	reply.read(bytes.data(), bytes.size());
	const auto size = reply.gcount();
	if (size > 0 && size < static_cast<std::streamsize>(bytes.size()))
	{
		const auto parsed = pbd::json::json_parser(std::string_view(bytes.data(), static_cast<usz>(size)), 8).parse();
		u32 request = 0;
		if (parsed.value && pbd::json::number32(parsed.value->find("requestId"), 1, UINT32_MAX, request) && request == replay.bookmark_request)
		{
			if (const auto* ok = parsed.value->find("ok"); ok && ok->kind == pbd::json::json_kind::boolean)
				replay.viewer_bookmarked = ok->truth ? bookmark_state::saved : bookmark_state::failed;
		}
	}
	constexpr u64 longest_wait = 10000;
	if (replay.viewer_bookmarked == bookmark_state::saving && now - replay.bookmark_requested_at > longest_wait)
		replay.viewer_bookmarked = bookmark_state::failed;
}

void pbd::session_runtime::replay_steps::bookmark_situation()
{
	using pbd::replay_viewer::bookmark_state;
	if (playback.replay.viewer_bookmarked == bookmark_state::saving || playback.replay.viewer_bookmarked == bookmark_state::saved)
		return;
	const auto text = pbd::replay_viewer::bookmark_request(++playback.replay.bookmark_request, playback.takeover.match,
		playback.takeover.start_frame, playback.takeover.port, playback.takeover.frames / 60);
	playback.replay.bookmark_requested_at = playback.replay.bookmark_next_look = pbd::steady_ms();
	const bool asked = playback.replay.control_file.write(text.data(), text.size()) == text.size();
	playback.replay.viewer_bookmarked = asked ? bookmark_state::saving : bookmark_state::failed;
}
